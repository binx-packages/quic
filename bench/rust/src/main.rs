// The works of bench/speed.bx with quinn and h3, both sides.
use bytes::{Buf, Bytes};
use http::{Request, Response};
use quinn::crypto::rustls::{QuicClientConfig, QuicServerConfig};
use quinn::{ClientConfig, Endpoint, ServerConfig};
use rustls::pki_types::pem::PemObject;
use rustls::pki_types::{CertificateDer, PrivateKeyDer};
use std::net::SocketAddr;
use std::sync::Arc;
use std::time::{Duration, Instant};

const BLOCK: usize = 262_144;
const MANY: usize = 64;
const CONNECTIONS: usize = 500;
const REQUESTS: usize = 20_000;

type Failure = Box<dyn std::error::Error + Send + Sync>;

fn provider() -> Arc<rustls::crypto::CryptoProvider> {
    Arc::new(rustls::crypto::aws_lc_rs::default_provider())
}

fn at(port: u16) -> SocketAddr {
    ([127, 0, 0, 1], port).into()
}

#[tokio::main]
async fn main() -> Result<(), Failure> {
    let args: Vec<String> = std::env::args().collect();
    let port: u16 = args[2].parse()?;
    match args[1].as_str() {
        "serve" => serve(port, &args[3]).await,
        "hold" => hold(port, &args[3]).await,
        what => {
            let took = work(what, port, &args[3]).await?;
            println!("{}", took.as_secs_f64() * 1000.0);
            Ok(())
        }
    }
}

// ================================================================ the server

fn listen(port: u16, dir: &str, protocol: &[u8]) -> Result<Endpoint, Failure> {
    let chain = CertificateDer::pem_file_iter(format!("{dir}/server.pem"))?.collect::<Result<Vec<_>, _>>()?;
    let key = PrivateKeyDer::from_pem_file(format!("{dir}/server.key"))?;
    let mut tls = rustls::ServerConfig::builder_with_provider(provider()).with_safe_default_protocol_versions()?.with_no_client_auth().with_single_cert(chain, key)?;
    tls.alpn_protocols = vec![protocol.to_vec()];
    Ok(Endpoint::server(ServerConfig::with_crypto(Arc::new(QuicServerConfig::try_from(tls)?)), at(port))?)
}

async fn serve(port: u16, dir: &str) -> Result<(), Failure> {
    let raw = listen(port, dir, b"speed")?;
    let web = listen(port + 1, dir, b"h3")?;
    println!("ready");
    tokio::spawn(async move {
        while let Some(incoming) = web.accept().await {
            tokio::spawn(async move {
                let Ok(c) = incoming.await else { return };
                let Ok(mut h) = h3::server::Connection::<_, Bytes>::new(h3_quinn::Connection::new(c)).await else { return };
                while let Ok(Some(one)) = h.accept().await {
                    tokio::spawn(async move {
                        let (_, mut s) = one.resolve_request().await?;
                        let r = Response::builder().header("content-type", "text/plain; charset=utf-8").header("content-length", "5").body(())?;
                        s.send_response(r).await?;
                        s.send_data(Bytes::from_static(b"hello")).await?;
                        s.finish().await?;
                        Ok::<(), Failure>(())
                    });
                }
            });
        }
    });
    while let Some(incoming) = raw.accept().await {
        tokio::spawn(async move {
            let Ok(c) = incoming.await else { return };
            while let Ok((mut out, mut from)) = c.accept_bi().await {
                tokio::spawn(async move {
                    let mut total = 0;
                    while let Some(chunk) = from.read_chunk(usize::MAX, true).await? {
                        total += chunk.bytes.len();
                    }
                    if total == 1 {
                        let block = vec![0u8; BLOCK];
                        for _ in 0..256 {
                            out.write_all(&block).await?;
                        }
                        out.finish()?;
                        let _ = out.stopped().await;
                        return Ok(());
                    }
                    out.write_all(total.to_string().as_bytes()).await?;
                    out.finish()?;
                    let _ = out.stopped().await;
                    Ok::<(), Failure>(())
                });
            }
        });
    }
    Ok(())
}

// ================================================================ the client

fn client(dir: &str, protocol: &[u8]) -> Result<Endpoint, Failure> {
    let mut roots = rustls::RootCertStore::empty();
    roots.add(CertificateDer::from_pem_file(format!("{dir}/ca.pem"))?)?;
    let mut tls = rustls::ClientConfig::builder_with_provider(provider()).with_safe_default_protocol_versions()?.with_root_certificates(roots).with_no_client_auth();
    tls.alpn_protocols = vec![protocol.to_vec()];
    // Whole handshakes, as the others make them here.
    tls.resumption = rustls::client::Resumption::disabled();
    let mut e = Endpoint::client(at(0))?;
    e.set_default_client_config(ClientConfig::new(Arc::new(QuicClientConfig::try_from(tls)?)));
    Ok(e)
}

fn share(all: usize, parts: usize, i: usize) -> usize {
    all / parts + usize::from(i < all % parts)
}

async fn work(what: &str, port: u16, dir: &str) -> Result<Duration, Failure> {
    let mut all = tokio::task::JoinSet::new();
    let from;
    match what {
        "connect" => {
            from = Instant::now();
            for i in 0..8 {
                let e = client(dir, b"speed")?;
                all.spawn(async move {
                    for _ in 0..share(CONNECTIONS, 8, i) {
                        e.connect(at(port), "shop.example")?.await?.close(0u32.into(), b"");
                    }
                    Ok::<(), Failure>(())
                });
            }
        }
        "requests" => {
            let c = client(dir, b"h3")?.connect(at(port + 1), "shop.example")?.await?;
            let (mut driver, h) = h3::client::new(h3_quinn::Connection::new(c)).await?;
            tokio::spawn(async move { std::future::poll_fn(|cx| driver.poll_close(cx)).await });
            from = Instant::now();
            for i in 0..MANY {
                let mut h = h.clone();
                all.spawn(async move {
                    for _ in 0..share(REQUESTS, MANY, i) {
                        let mut s = h.send_request(Request::get("https://shop.example/").body(())?).await?;
                        s.finish().await?;
                        s.recv_response().await?;
                        let mut body = Vec::new();
                        while let Some(mut data) = s.recv_data().await? {
                            let n = data.remaining();
                            body.extend_from_slice(&data.copy_to_bytes(n));
                        }
                        if body != b"hello" {
                            return Err("another answer".into());
                        }
                    }
                    Ok(())
                });
            }
        }
        _ => {
            let c = client(dir, b"speed")?.connect(at(port), "shop.example")?.await?;
            if what == "down" {
                from = Instant::now();
                let (mut out, mut back) = c.open_bi().await?;
                out.write_all(b"1").await?;
                out.finish()?;
                let mut total = 0;
                while let Some(chunk) = back.read_chunk(usize::MAX, true).await? {
                    total += chunk.bytes.len();
                }
                if total != 256 * BLOCK {
                    return Err("less came".into());
                }
                return Ok(from.elapsed());
            }
            let streams = if what == "one" { 1 } else { MANY };
            let block = Arc::new(vec![0u8; BLOCK]);
            from = Instant::now();
            for _ in 0..streams {
                let c = c.clone();
                let block = block.clone();
                all.spawn(async move {
                    let (mut out, mut back) = c.open_bi().await?;
                    for _ in 0..256 / streams {
                        out.write_all(&block).await?;
                    }
                    out.finish()?;
                    let told = back.read_to_end(100).await?;
                    if told != (256 / streams * BLOCK).to_string().as_bytes() {
                        return Err("the server counted something else".into());
                    }
                    Ok(())
                });
            }
        }
    }
    while let Some(one) = all.join_next().await {
        one??;
    }
    Ok(from.elapsed())
}

async fn hold(port: u16, dir: &str) -> Result<(), Failure> {
    let e = client(dir, b"speed")?;
    let mut all = Vec::new();
    for _ in 0..CONNECTIONS {
        all.push(e.connect(at(port), "shop.example")?.await?);
    }
    println!("held");
    tokio::time::sleep(Duration::from_secs(8)).await;
    println!("{}", all.len());
    Ok(())
}
