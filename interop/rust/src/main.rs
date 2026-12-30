// The other side of the interop tests, with quinn: a server that sends everything back,
// and a client that tries one thing after the other and says how each went.
use quinn::crypto::rustls::{QuicClientConfig, QuicServerConfig};
use quinn::{ClientConfig, Connection, Endpoint, EndpointConfig, ServerConfig, TransportConfig, VarInt};
use rustls::pki_types::pem::PemObject;
use rustls::pki_types::{CertificateDer, PrivateKeyDer};
use std::collections::HashMap;
use std::future::Future;
use std::net::SocketAddr;
use std::sync::Arc;
use std::time::Duration;

mod web;

type Failure = Box<dyn std::error::Error + Send + Sync>;

fn transport() -> Arc<TransportConfig> {
    let mut t = TransportConfig::default();
    t.max_concurrent_bidi_streams(200u32.into());
    t.max_concurrent_uni_streams(200u32.into());
    t.max_idle_timeout(Some(Duration::from_secs(10).try_into().unwrap()));
    t.datagram_receive_buffer_size(Some(1 << 20));
    Arc::new(t)
}

fn chain(path: &str) -> Vec<CertificateDer<'static>> {
    CertificateDer::pem_file_iter(path).unwrap().map(|c| c.unwrap()).collect()
}

fn roots(path: &str) -> Arc<rustls::RootCertStore> {
    let mut store = rustls::RootCertStore::empty();
    for c in chain(path) {
        store.add(c).unwrap();
    }
    Arc::new(store)
}

fn versions(arg: &str) -> EndpointConfig {
    let mut c = EndpointConfig::default();
    if arg == "2" {
        c.supported_versions(vec![0x6b3343cf]);
    }
    c
}

// ================================================================ the server

fn server_tls(args: &HashMap<String, String>) -> Result<rustls::ServerConfig, Failure> {
    let builder = rustls::ServerConfig::builder();
    let builder = if args.contains_key("ask") {
        let check = rustls::server::WebPkiClientVerifier::builder(roots(&args["ca"])).build()?;
        builder.with_client_cert_verifier(check)
    } else {
        builder.with_no_client_auth()
    };
    let mut tls = builder.with_single_cert(chain(&args["cert"]), PrivateKeyDer::from_pem_file(&args["key"])?)?;
    tls.max_early_data_size = u32::MAX;
    Ok(tls)
}

async fn serve(args: &HashMap<String, String>) -> Result<(), Failure> {
    let mut tls = server_tls(args)?;
    tls.alpn_protocols = vec![b"cafe".to_vec()];
    let mut config = ServerConfig::with_crypto(Arc::new(QuicServerConfig::try_from(tls)?));
    config.transport_config(transport());
    let at: SocketAddr = format!("127.0.0.1:{}", args["port"]).parse()?;
    let socket = std::net::UdpSocket::bind(at)?;
    let e = Endpoint::new(EndpointConfig::default(), Some(config), socket, Arc::new(quinn::TokioRuntime))?;
    println!("ready");
    while let Some(incoming) = e.accept().await {
        if args.contains_key("retry") && !incoming.remote_address_validated() {
            let _ = incoming.retry();
            continue;
        }
        tokio::spawn(async move {
            let Ok(connecting) = incoming.accept() else { return };
            let c = match connecting.into_0rtt() {
                Ok((c, _)) => c,
                Err(connecting) => match connecting.await {
                    Ok(c) => c,
                    Err(_) => return,
                },
            };
            echo(c).await;
        });
    }
    Ok(())
}

async fn echo(c: Connection) {
    let d = c.clone();
    tokio::spawn(async move {
        while let Ok(m) = d.read_datagram().await {
            let _ = d.send_datagram(m);
        }
    });
    let u = c.clone();
    tokio::spawn(async move {
        while let Ok(mut r) = u.accept_uni().await {
            let u = u.clone();
            tokio::spawn(async move {
                let Ok(data) = r.read_to_end(100 << 20).await else { return };
                let Ok(mut s) = u.open_uni().await else { return };
                let _ = s.write_all(&data).await;
                let _ = s.finish();
            });
        }
    });
    while let Ok((mut s, mut r)) = c.accept_bi().await {
        let c = c.clone();
        tokio::spawn(async move {
            let Ok(data) = r.read_to_end(100 << 20).await else {
                let _ = s.reset(7u32.into());
                return;
            };
            match data.as_slice() {
                b"please reset" => {
                    let _ = s.reset(42u32.into());
                }
                b"please close" => c.close(9u32.into(), b"as you wish"),
                _ => {
                    let _ = s.write_all(&data).await;
                    let _ = s.finish();
                    let _ = s.stopped().await;
                }
            }
        });
    }
}

// ================================================================ the client

async fn attempt<F: Future<Output = Result<(), Failure>>>(name: &str, f: F) {
    match tokio::time::timeout(Duration::from_secs(15), f).await {
        Ok(Ok(())) => println!("ok {name}"),
        Ok(Err(e)) => println!("FAILED {name}: {e}"),
        Err(_) => println!("FAILED {name}: nothing for 15 seconds"),
    }
}

async fn ping(c: &Connection, data: &[u8]) -> Result<(), Failure> {
    let (mut s, mut r) = c.open_bi().await?;
    let sent = data.to_vec();
    tokio::spawn(async move {
        let _ = s.write_all(&sent).await;
        let _ = s.finish();
    });
    let back = r.read_to_end(100 << 20).await?;
    if back != data {
        return Err(format!("{} of {} bytes came back", back.len(), data.len()).into());
    }
    Ok(())
}

fn roots_of(args: &HashMap<String, String>) -> Arc<rustls::RootCertStore> {
    roots(&args["ca"])
}

fn client_tls(args: &HashMap<String, String>, roots: Arc<rustls::RootCertStore>) -> Result<rustls::ClientConfig, Failure> {
    let builder = rustls::ClientConfig::builder().with_root_certificates(roots);
    Ok(if args.contains_key("cert") {
        builder.with_client_auth_cert(chain(&args["cert"]), PrivateKeyDer::from_pem_file(&args["key"])?)?
    } else {
        builder.with_no_client_auth()
    })
}

async fn client(args: &HashMap<String, String>) -> Result<(), Failure> {
    let mut tls = client_tls(args, roots_of(args))?;
    tls.alpn_protocols = vec![b"cafe".to_vec()];
    tls.enable_early_data = true;
    let mut config = ClientConfig::new(Arc::new(QuicClientConfig::try_from(tls)?));
    config.transport_config(transport());
    let v = args.get("version").map(String::as_str).unwrap_or("1");
    if v == "2" {
        config.version(0x6b3343cf);
    }
    let socket = std::net::UdpSocket::bind("127.0.0.1:0")?;
    let mut e = Endpoint::new(versions(v), None, socket, Arc::new(quinn::TokioRuntime))?;
    e.set_default_client_config(config);
    let to: SocketAddr = format!("127.0.0.1:{}", args["port"]).parse()?;

    let c = match tokio::time::timeout(Duration::from_secs(15), e.connect(to, "shop.example")?).await? {
        Ok(c) => {
            println!("ok handshake");
            c
        }
        Err(e) => {
            println!("FAILED handshake: {e}");
            return Ok(());
        }
    };
    let big = b"0123456789abcdef".repeat((5 << 20) / 16);
    attempt("small", ping(&c, b"hello")).await;
    attempt("empty", ping(&c, b"")).await;
    attempt("5 MB", ping(&c, &big)).await;
    attempt("300 streams", async {
        let mut all = tokio::task::JoinSet::new();
        for i in 0..300 {
            let c = c.clone();
            all.spawn(async move { ping(&c, format!("stream {i}").as_bytes()).await });
        }
        while let Some(one) = all.join_next().await {
            one??;
        }
        Ok(())
    })
    .await;
    attempt("one way", async {
        let mut s = c.open_uni().await?;
        s.write_all(b"up").await?;
        s.finish()?;
        let data = c.accept_uni().await?.read_to_end(100).await?;
        if data != b"up" { Err("other bytes".into()) } else { Ok(()) }
    })
    .await;
    attempt("messages", async {
        c.send_datagram(b"message".to_vec().into())?;
        if c.read_datagram().await?.as_ref() != b"message" { Err("other bytes".into()) } else { Ok(()) }
    })
    .await;
    attempt("reset", async {
        let (mut s, mut r) = c.open_bi().await?;
        s.write_all(b"please reset").await?;
        s.finish()?;
        match r.read_to_end(100).await {
            Err(quinn::ReadToEndError::Read(quinn::ReadError::Reset(code))) if code == VarInt::from_u32(42) => Ok(()),
            other => Err(format!("got {other:?}").into()),
        }
    })
    .await;
    attempt("new keys", async {
        for _ in 0..3 {
            c.force_key_update();
            ping(&c, &big[..100_000]).await?;
        }
        Ok(())
    })
    .await;
    attempt("another way", async {
        e.rebind(std::net::UdpSocket::bind("127.0.0.1:0")?)?;
        ping(&c, &big[..200_000]).await?;
        ping(&c, b"again").await
    })
    .await;
    attempt("closed by the server", async {
        let (mut s, _r) = c.open_bi().await?;
        s.write_all(b"please close").await?;
        s.finish()?;
        match c.closed().await {
            quinn::ConnectionError::ApplicationClosed(a) if a.error_code == VarInt::from_u32(9) && a.reason.as_ref() == b"as you wish" => Ok(()),
            other => Err(format!("got {other}").into()),
        }
    })
    .await;
    attempt("coming back with early data", async {
        let (c, taken) = e.connect(to, "shop.example")?.into_0rtt().map_err(|_| "no early data")?;
        ping(&c, b"early").await?;
        if !taken.await {
            return Err("it was refused".into());
        }
        c.close(0u32.into(), b"");
        Ok(())
    })
    .await;
    e.wait_idle().await;
    Ok(())
}

#[tokio::main]
async fn main() -> Result<(), Failure> {
    rustls::crypto::ring::default_provider().install_default().unwrap();
    let mut args = HashMap::new();
    for a in std::env::args().skip(1) {
        let (k, v) = a.trim_start_matches('-').split_once('=').map(|(k, v)| (k.to_string(), v.to_string())).unwrap_or((a.trim_start_matches('-').to_string(), String::new()));
        args.insert(k, v);
    }
    if args.contains_key("serve-web") {
        web::serve(&args).await
    } else if args.contains_key("web") {
        web::client(&args).await
    } else if args.contains_key("serve") { serve(&args).await } else { client(&args).await }
}
