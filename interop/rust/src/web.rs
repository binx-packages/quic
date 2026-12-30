// The same for HTTP/3, with h3 on top of quinn.
use crate::{Failure, attempt, client_tls, roots_of, server_tls, transport};
use bytes::{Buf, Bytes};
use h3::client::SendRequest;
use http::{HeaderMap, Method, Request, Response};
use quinn::crypto::rustls::{QuicClientConfig, QuicServerConfig};
use quinn::{ClientConfig, Endpoint, EndpointConfig, ServerConfig};
use std::collections::HashMap;
use std::net::SocketAddr;
use std::sync::Arc;

type Asker = SendRequest<h3_quinn::OpenStreams, Bytes>;

fn big() -> Bytes {
    b"0123456789abcdef".repeat((5 << 20) / 16).into()
}

// ================================================================ the server

pub async fn serve(args: &HashMap<String, String>) -> Result<(), Failure> {
    let mut tls = server_tls(args)?;
    tls.alpn_protocols = vec![b"h3".to_vec()];
    let mut config = ServerConfig::with_crypto(Arc::new(QuicServerConfig::try_from(tls)?));
    config.transport_config(transport());
    let at: SocketAddr = format!("127.0.0.1:{}", args["port"]).parse()?;
    let e = Endpoint::new(EndpointConfig::default(), Some(config), std::net::UdpSocket::bind(at)?, Arc::new(quinn::TokioRuntime))?;
    println!("ready");
    while let Some(incoming) = e.accept().await {
        tokio::spawn(async move {
            // Not before the handshake is over: quinn never wakes whoever opened a stream while
            // the client's first message was still incomplete, or got another question.
            let Ok(c) = incoming.await else { return };
            let Ok(mut h) = h3::server::builder().build::<_, Bytes>(h3_quinn::Connection::new(c)).await else { return };
            while let Ok(Some(one)) = h.accept().await {
                tokio::spawn(async move {
                    if let Ok((req, stream)) = one.resolve_request().await {
                        let _ = answer(req, stream).await;
                    }
                });
            }
        });
    }
    Ok(())
}

async fn answer(req: Request<()>, stream: h3::server::RequestStream<h3_quinn::BidiStream<Bytes>, Bytes>) -> Result<(), Failure> {
    let (mut out, mut from) = stream.split();
    let found = matches!(req.uri().path(), "/hello" | "/echo" | "/big" | "/after");
    out.send_response(Response::builder().status(if found { 200 } else { 404 }).body(())?).await?;
    match req.uri().path() {
        "/hello" if req.method() != Method::HEAD => {
            let mut text = b"hello ".to_vec();
            text.extend_from_slice(req.headers().get("x-name").map(|v| v.as_bytes()).unwrap_or_default());
            out.send_data(text.into()).await?;
        }
        "/big" => out.send_data(big()).await?,
        "/echo" => {
            while let Some(mut data) = from.recv_data().await? {
                let n = data.remaining();
                out.send_data(data.copy_to_bytes(n)).await?;
            }
        }
        "/after" => {
            let mut size = 0;
            while let Some(data) = from.recv_data().await? {
                size += data.remaining();
            }
            let sum = from.recv_trailers().await?.and_then(|t| t.get("x-sum").cloned());
            out.send_data("body".into()).await?;
            let mut t = HeaderMap::new();
            t.insert("x-sum", format!("{size} {}", sum.as_ref().and_then(|v| v.to_str().ok()).unwrap_or("")).parse()?);
            out.send_trailers(t).await?;
        }
        _ => {}
    }
    out.finish().await?;
    Ok(())
}

// ================================================================ the client

async fn ask(h: &mut Asker, method: &str, path: &str, body: Option<Bytes>) -> Result<(u16, Vec<u8>), Failure> {
    let req = Request::builder().method(method).uri(format!("https://shop.example{path}")).header("x-name", "Zoé".as_bytes()).body(())?;
    let (mut out, mut from) = h.send_request(req).await?.split();
    tokio::spawn(async move {
        if let Some(b) = body {
            let _ = out.send_data(b).await;
        }
        let _ = out.finish().await;
    });
    let r = from.recv_response().await?;
    let mut all = Vec::new();
    while let Some(mut data) = from.recv_data().await? {
        let n = data.remaining();
        all.extend_from_slice(&data.copy_to_bytes(n));
    }
    Ok((r.status().as_u16(), all))
}

async fn expect(h: &mut Asker, method: &str, path: &str, body: Option<Bytes>, code: u16, want: &[u8]) -> Result<(), Failure> {
    let (got, data) = ask(h, method, path, body).await?;
    if got != code || data != want {
        return Err(format!("got {got} with {} bytes", data.len()).into());
    }
    Ok(())
}

async fn after(h: &mut Asker) -> Result<(), Failure> {
    let req = Request::builder().method("POST").uri("https://shop.example/after").body(())?;
    let mut s = h.send_request(req).await?;
    s.send_data("abc".into()).await?;
    let mut t = HeaderMap::new();
    t.insert("x-sum", "42".parse()?);
    s.send_trailers(t).await?;
    s.finish().await?;
    s.recv_response().await?;
    while s.recv_data().await?.is_some() {}
    let got = s.recv_trailers().await?;
    if got.as_ref().and_then(|t| t.get("x-sum")).map(|v| v.as_bytes()) != Some(b"3 42") {
        return Err(format!("got {got:?}").into());
    }
    Ok(())
}

pub async fn client(args: &HashMap<String, String>) -> Result<(), Failure> {
    let mut tls = client_tls(args, roots_of(args))?;
    tls.alpn_protocols = vec![b"h3".to_vec()];
    tls.enable_early_data = true;
    let mut config = ClientConfig::new(Arc::new(QuicClientConfig::try_from(tls)?));
    config.transport_config(transport());
    let mut e = Endpoint::client("127.0.0.1:0".parse()?)?;
    e.set_default_client_config(config);
    let to: SocketAddr = format!("127.0.0.1:{}", args["port"]).parse()?;
    let c = e.connect(to, "shop.example")?.await?;
    let (mut driver, mut h) = h3::client::new(h3_quinn::Connection::new(c.clone())).await?;
    let drive = tokio::spawn(async move { std::future::poll_fn(|cx| driver.poll_close(cx)).await });

    attempt("a question", expect(&mut h, "GET", "/hello", None, 200, "hello Zoé".as_bytes())).await;
    attempt("only the head", expect(&mut h, "HEAD", "/hello", None, 200, b"")).await;
    attempt("a body back", expect(&mut h, "POST", "/echo", Some("bonjour".into()), 200, b"bonjour")).await;
    attempt("5 MB back", expect(&mut h, "POST", "/echo", Some(big()), 200, &big())).await;
    attempt("5 MB", expect(&mut h, "GET", "/big", None, 200, &big())).await;
    attempt("not found", async {
        let (code, _) = ask(&mut h, "GET", "/nothing", None).await?;
        if code == 404 { Ok(()) } else { Err(format!("got {code}").into()) }
    })
    .await;
    attempt("300 questions", async {
        let mut all = tokio::task::JoinSet::new();
        for _ in 0..300 {
            let mut h = h.clone();
            all.spawn(async move { expect(&mut h, "GET", "/hello", None, 200, "hello Zoé".as_bytes()).await });
        }
        while let Some(one) = all.join_next().await {
            one??;
        }
        Ok(())
    })
    .await;
    attempt("headers after the body", after(&mut h)).await;
    drop(h);
    let _ = drive.await;
    attempt("coming back with an early question", async {
        let (c, taken) = e.connect(to, "shop.example")?.into_0rtt().map_err(|_| "no early data")?;
        let (_driver, mut h) = h3::client::new(h3_quinn::Connection::new(c.clone())).await?;
        expect(&mut h, "GET", "/hello", None, 200, "hello Zoé".as_bytes()).await?;
        if !taken.await {
            return Err("it was refused".into());
        }
        Ok(())
    })
    .await;
    Ok(())
}
