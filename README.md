# quic

QUIC and HTTP/3 for [BinX](https://binx-lang.org), clients and servers: many streams at once over UDP, always encrypted, and a connection goes on when a packet gets lost or the computer moves to another network.

A web server that speaks HTTPS and HTTP/3 on the same port, with the routes that the app has already:

```
import http
import quic

fn main() -> ! {
  let app = http.routes().get('/', fn(_r: http.Request) => http.text("hello"))
  quic.serve(443, "cert.pem", "key.pem", app.answer)
}
```

A client:

```
let web = quic.web(quic.Web())
print(web.get("https://shop.example/menu")?.body)
web.close()
```

And a protocol of your own, without HTTP:

```
let cafe = quic.connect("shop.example", 4433, quic.Client(protocols: ["cafe"]))
let order = cafe.open()
order.write_last("a latte, please".to_bytes())
print(order.read_all(100_000)?.to_string_lossy())
cafe.close(0, "")
```

The server's certificate is always checked. There's no setting that turns it off.

## Contents

- [Installing](#installing)
- [A web server](#a-web-server)
- [Requests in pieces](#requests-in-pieces)
- [Asking with HTTP/3](#asking-with-http3)
- [A server of your own](#a-server-of-your-own)
- [Connecting](#connecting)
- [Streams](#streams)
- [Messages that may get lost](#messages-that-may-get-lost)
- [A connection](#a-connection)
- [Coming back faster](#coming-back-faster)
- [Another network](#another-network)
- [Certificates](#certificates)
- [Failures](#failures)
- [Limits](#limits)
- [Security](#security)
- [All other settings](#all-other-settings)
- [Looking inside](#looking-inside)
- [What isn't here](#what-isnt-here)
- [Speed](#speed)
- [Tests](#tests)

## Installing

```
binx add github.com/binx-packages/quic
binx allow quic          # the network, files, the environment and a little C
```

The C is one file, [c/udp.c](c/udp.c): UDP with what BinX's standard library doesn't have yet, which is marks of the network (ECN), packets that nobody may cut in pieces, and many of them with one call to the system. Everything else, the cryptography of the standard library apart, is BinX.

Whole programs to copy are in [examples/](examples): [cafe.bx](examples/cafe.bx), [shop.bx](examples/shop.bx), [pieces.bx](examples/pieces.bx), [again.bx](examples/again.bx). Each brings its own server and runs on your computer alone.

**A firewall** has to let UDP through on the port, not only TCP.

## A web server

| Function | What it does |
|---|---|
| `quic.serve(443, "cert.pem", "key.pem", app.answer)` | HTTPS over TCP and HTTP/3 over UDP on one port, until the program is asked to end (Ctrl-C, SIGTERM). Requests that are being answered then get ten seconds. Answers over TCP say that HTTP/3 is here (`Alt-Svc`): that's how browsers find it. |
| `quic.serve_with(port, cert, key, server, site, shutdown)` | The same with your own [`Server`](#a-server-of-your-own), `Site` and `http.Graceful(seconds)` or `http.Immediate`. |
| `quic.site(443, server, site)` | Only HTTP/3. Gives an `OpenSite` at once. |
| `quic.site_at(place, server, site)` | At one address, or with other settings of the [port](#a-server-of-your-own). |
| `quic.attend(conn, site)` | Answers the requests of one connection that you accepted yourself. |

`app.answer` is the function of `http.routes()`: parameters, forms, checks, cookies and the kinds of failures work as they do with `serve`. What a route can't have here is a WebSocket: it gets a 501 (see [What isn't here](#what-isnt-here)).

```
let app = http.routes().get('/menu', menu).post('/orders', add)
let site = quic.site(443, quic.Server(
  identities: [quic.identity_files("cert.pem", "key.pem")?],
), quic.Site(app.answer))
site.wait()
```

| `OpenSite` | |
|---|---|
| `port` | Which one it got, when 0 was asked for. |
| `stop(seconds)` | Takes nobody new, says goodbye, and gives requests that are being answered so many seconds. Says whether all were finished. |
| `wait()` | Until somebody calls `stop`. |
| `totals()` | How many connections there are, and what was [counted](#looking-inside). |
| `alt_svc(seconds)`, `announced(handler)` | The value of an `Alt-Svc` header, and a handler that adds it: for a server over TCP that runs beside this one. |

## Requests in pieces

A `handler` gets a whole request. With `incoming` the program gets each request when its headers are there, and reads and writes the bodies as they come:

```
fn receive(r: quic.Incoming) -> ! {
  r.start(200, [])
  var total = 0
  while true {
    let piece = r.read()
    match piece {
      some(data) -> total += data.len()
      none -> break
    }
  }
  r.write_text("thank you")
  r.finish_with([http.Header("x-bytes", "{total}")])
}
```

`quic.Site(incoming: fn(r) { receive(r) catch _ {} })` uses it; [pieces.bx](examples/pieces.bx) is the whole program. It's called in a process of its own for each request.

| `Incoming` | |
|---|---|
| `method`, `path`, `authority`, `scheme`, `headers`, `header(name)` | What is asked. |
| `peer()` | The client's address. |
| `early` | Whether it came as [early data](#coming-back-faster): somebody may have recorded it and sent it again. |
| `read()`, `read_all(limit)`, `trailers()` | The body, and the headers after it. |
| `inform(103, headers)` | An answer before the answer. |
| `start(code, headers)`, `write(data)`, `write_text(text)`, `finish()`, `finish_with(trailers)` | The answer in pieces. |
| `answer(response)`, `request()` | The answer as an `http.Response`, and the request as an `http.Request` without its body. |
| `prioritize(quic.Priority(urgency: 1))` | How urgent the answer is, 0 (first) to 7, instead of what the client said. |
| `protocol` | For a CONNECT: what is spoken from now on. Needs `connect: true` in `Site`. |
| `send_message(data)`, `receive_message(ms)` | Datagrams that belong to the request (RFC 9297). Need `datagrams: true`. |
| `send_capsule(capsule)`, `receive_capsule(most)` | Messages inside the body, for protocols that use them. |
| `any_speed()` | The body may be as slow as it likes from now on: for one that stays open and brings something now and then. |
| `give_up(code)`, `stream()`, `connection()` | Ends it, and what is below. |

| Setting of `Site` | |
|---|---|
| `handler`, `incoming` | Who gets the requests. One of them. |
| `connect` | Takes CONNECT for other protocols (RFC 9220). |
| `datagrams` | Datagrams with requests. |
| `compress` | Remembers headers that are sent often: fewer bytes, a little more time. |
| `more_terms`, `other_streams` | Settings and streams that an extension of HTTP/3 brings along. |
| The [limits](#limits) | `max_head`, `max_body`, `max_kept`, `max_kept_in_all`, `head_time`, `body_time`, `send_time`, `slowest`, `table`, `blocked`. |

## Asking with HTTP/3

`quic.web(settings)` is a client that keeps one connection to each server, for as many requests at once as you like. `quic.web_at(place, settings)` is one that goes out from an address or port of your choice.

| `OpenWeb` | |
|---|---|
| `get(url)`, `head(url)`, `delete(url)` | An `http.Response`. |
| `post(url, data)`, `put(url, data)`, `patch(url, data)` | The data goes as JSON. |
| `send(quic.Ask(method, url, headers: ..., body: ...))` | Any other. With `only_open: true` it fails when there's no connection yet, instead of making one. |
| `open(ask)` | An `Exchange`: question and answer in pieces. |
| `close_idle()`, `close()` | Ends the connections that no request uses, or all. |

```
let x = web.open(quic.Ask("PUT", "https://shop.example/photos/1"))
x.write(first_part)
x.write(second_part)
x.finish()
print("{x.answer()?.code}")
print(x.read_all(1_000)?.to_string_lossy())
```

| `Exchange` | |
|---|---|
| `write(data)`, `write_text(text)`, `finish()`, `finish_with(trailers)` | The question's body. |
| `answer()` | Its `code`, `headers` and `length` (-1 when it wasn't said). `next_head()` also gives those from 100 to 199 before it. |
| `read()`, `read_all(limit)`, `trailers()` | The answer's body, and the headers after it. |
| `send_message`, `receive_message`, `send_capsule`, `receive_capsule` | As for `Incoming`. |
| `close()`, `give_up(code)`, `stream()`, `connection()` | Done with it: what wasn't read isn't wanted. |

| Setting of `Web` | | If you say nothing |
|---|---|---|
| `client` | Authorities, versions, windows: a [`Client`](#connecting). | |
| `gzip` | Asks for packed answers and unpacks them. | `true` |
| `redirects` | How often an answer may send it elsewhere. `authorization` and `cookie` stay with the server they were meant for. | 5 |
| `max_servers` | Connections that are kept. | 100 |
| `datagrams`, `compress`, `more_terms`, `other_streams` | As in `Site`. | |
| The [limits](#limits) | `max_head`, `max_body`, `answer_time`, `body_time`, `send_time`, `slowest`, `table`, `blocked`. | |

A request is sent a second time by itself only when the server says that it never looked at it, or when a kept connection turned out to be gone and the method changes nothing (GET, HEAD, OPTIONS).

`quic.speak_to(conn, web)` speaks HTTP/3 over a connection of your own: `open(ask)` as above, and `terms(ms)` with what the server's settings say.

## A server of your own

```
let server = quic.listen(4433, quic.Server(
  protocols: ["cafe"],
  identities: [quic.identity_files("cert.pem", "key.pem")?],
))
server.each(fn(c: quic.Conn) { ... })
```

`protocols` are the names of what you speak (ALPN), the best first. A client that speaks none of them doesn't get in.

| Function | |
|---|---|
| `quic.listen(port, server)` | On all of this computer's addresses. |
| `quic.listen_at(place, server)` | At one address: `quic.Place(address: "127.0.0.1", port: 4433)`. |
| `quic.endpoint(place)` | A port that can do both: `serve(server)` and `connect(host, port, client)`. |

| `Endpoint` | |
|---|---|
| `each(handle)` | Runs `handle` for each connection, in a process of its own. |
| `accept()`, `accept_within(ms)` | The next connection, `none` once the endpoint is closed. |
| `connect(host, port, client)` | A connection that goes out from this port. |
| `port`, `totals()` | Which port, and what was counted. |
| `stop()` | Lets nobody new in; the connections that are open go on. |
| `close(code, why)` | Ends them too. |
| `wait_closed(ms)` | Whether the last one ended in this time. The port is free then. |
| `receive_other()`, `send_other(host, port, data)` | Packets of another protocol on the same port, which begin with a byte below 64. |

`Place` holds what belongs to a port:

| Setting of `Place` | | If you say nothing |
|---|---|---|
| `address`, `port` | Where. Port 0 is any free one. | all, 0 |
| `buffer` | Bytes that the system keeps while the program is busy. It may give less. | 4 MB |
| `share` | Several programs on one port, among which the system divides connections. Connections that move to another network need one program for each port. | `false` |
| `fast` | On macOS: many packets with one call that Apple doesn't document. Linux does it anyway. | `false` |
| `id_size` | Bytes of the ids of connections, 4 to 20. | 8 |
| `make_id` | Your own ids, for a balancer that finds the right server by them. They must not say anything about the connection, and never come twice. | random |
| `reset_key` | 32 bytes, the same after a restart: then clients are told at once that the server forgot them, instead of waiting. | made at the start |
| `strangers_a_second` | Answers to packets that belong to no connection. | 100 |
| `tell_versions` | Whether somebody with an unknown version of QUIC is told which are spoken. | `true` |

### Who gets in

`decide` is asked about each new visitor, after the [limits](#limits):

```
let door = fn(v: quic.Visitor) -> quic.Decision {
  v.connections > 5_000 and not v.proven ? "retry" : "accept"
}
let server = quic.listen(4433, quic.Server(protocols: ["cafe"], identities: ids, decide: door))
```

A `Visitor` has `address`, `proven` (whether it showed that it receives packets there; until then anybody can have written that address), `version`, `id`, `connections` and `handshakes`. The decisions: `accept`, `retry` (prove the address first), `refuse` (says no), `ignore` (says nothing). `settings_for` gives some visitors other `Settings`.

## Connecting

`quic.connect(host, port, quic.Client(...))` waits until both sides know each other. `quic.connect_from(place, host, port, client)` does it with settings for its [port](#a-server-of-your-own).

| Setting of `Client` | | If you say nothing |
|---|---|---|
| `protocols` | What you speak, the best first. | |
| `name` | The name that has to be in the server's certificate. | the host |
| `roots` | The authorities that it may come from. | those of this computer |
| `check` | One more look at the certificates, after they were found good: a function that fails refuses them. | |
| `identities` | Your own certificate, for a server that asks for one. | |
| `memory`, `early` | [Coming back faster](#coming-back-faster). | |
| `versions` | `"1"`, `"2"`. When the server speaks only others of them, it's asked again. | both |
| `suites`, `groups` | [Algorithms](#security). | all |
| `settings` | Everything about the connection: [below](#all-other-settings). | |

## Streams

A connection carries many streams. Each is in order by itself, and none waits for another: a lost packet holds up only what was in it.

| Function of a connection | |
|---|---|
| `open()`, `open_within(ms)` | A stream with two directions. Waits while the other side takes no more. |
| `open_one_way()`, `open_one_way_within(ms)` | One that only brings bytes there. |
| `accept()`, `accept_one_way()`, `..._within(ms)` | The next one that the other side opened, `none` once the connection is over. It hears of a stream with its first bytes. |

| Writing | |
|---|---|
| `write(data)`, `write_text(text)` | Waits while more than `send_buffer` bytes aren't there yet. |
| `write_within(data, ms)` | The same, for so long at most. |
| `try_write(data)` | Only what there's room for now: gives how many bytes. |
| `write_last(data)`, `finish()` | The end. |
| `arrived()`, `arrived_within(ms)` | Waits until the other side has everything. `close` of a connection doesn't wait for that. |
| `reset(code)` | Gives it up. `reset_after(code, bytes)`: the first bytes still arrive, when the other side knows how (`report().keeps_parts`). |
| `stopped()` | The code with which the other side said that it wants no more. |
| `prioritize(urgency, takes_turns)` | From 0 (first) to 7. Among those as urgent as itself it takes turns, or goes on until it's done. |

| Reading | |
|---|---|
| `read()`, `read_most(most)`, `read_within(ms)` | The next bytes, `none` at the end. |
| `read_all(limit)`, `read_all_within(limit, ms)` | Everything. More than `limit` bytes is a failure. |
| `read_exact(size)` | Exactly so many. |
| `look(most, ms)` | The next bytes, which stay the next ones. |
| `read_any(most, ms)` | Bytes as soon as they arrive, also when some before them are missing: a `Piece` whose `at` says where they belong. |
| `read_piece(most, ms)` | A `Piece`: `data`, `at`, and whether it came `early`. |
| `stop(code)` | The rest isn't wanted. |
| `report()` | `written`, `arrived`, `came`, `read`, `size` (-1 while unknown), `urgency`, `takes_turns`, and `came_on_all`: what came on all streams of the connection. |

### Streams and slow strangers

**A stream has no limit of its own for somebody who is slow.** The package can't know whether your protocol sends a film or one word an hour, so nothing here is decided for you. (HTTP/3 has [such limits](#slow-clients).) `idle_timeout` doesn't help: a program that says "I'm still here" every few seconds is never idle. For strangers, your program has to do this itself:

- **Reading:** `read_all_within(limit, ms)`, never `read_all` or `read` without a time. Its time is for the whole. The time of `read_within(ms)` is only for the next bytes, and one byte is enough for it: in a loop, also count what came, and end the stream when it's too little.
- **Writing:** `write_within(data, ms)`, never `write`, which waits for ever once `send_buffer` is full. It fails when there's no room in time, though some of the bytes may have left.
- **At the end:** `write_last` and `finish` don't wait. What is still to be sent stays in memory until the other side takes it or the connection ends. Call `arrived_within(ms)`, and `reset(code)` when that fails.
- **For a large answer on a slow line,** compare `report().arrived` every now and then: as long as it grows fast enough, all is well.

```
stream.write_last(answer)
stream.arrived_within(30_000) catch _ { stream.reset(1) }
```

## Messages that may get lost

For games, sound, positions: what is late is worth nothing. Both sides turn them on with `settings: quic.Settings(datagrams: true)`.

| | |
|---|---|
| `send_message(data)` | Sends it once. When too many wait to leave, the oldest goes. |
| `send_message_wait(data)` | Waits for room instead. |
| `receive_message()`, `receive_message_within(ms)` | The next one. |
| `max_message()` | The largest that fits, about 1,400 bytes; 0 when the other side takes none. |

## A connection

| | |
|---|---|
| `report()` | Everything about it now: [Looking inside](#looking-inside). |
| `close(code, why)` | Ends it at once, with a number and words of your own. What isn't there yet is lost: `settle(ms)` waits for it first. |
| `is_open()`, `ended()`, `wait_closed()`, `wait_closed_within(ms)` | How it ended: an `End` with `cause`, `code`, `why`, and `by_app` when the code is the program's. |
| `end_channel()` | The same for a `select`. Whoever takes the `End` puts it back. |
| `ready()`, `ready_within(ms)` | Waits for the end of the handshake, which only a connection with early data hasn't had yet. |
| `ping()`, `new_keys()` | Both also happen by themselves. |
| `exported(label, context, size)` | Bytes that only these two sides know (RFC 8446, 7.5), for a protocol of your own. |
| `let_in(streams, one_way)`, `widen(bytes)`, `hold(bytes)` | More streams, a larger window, another `send_buffer`, from now on. |
| `release(one_way)` | Lets one more stream in, with `release_streams: false`: after the work that a stream asked for, not only after its last byte. |
| `fail(code, why)` | `close` with one of the protocol's own codes. |

## Coming back faster

A client with a memory needs no certificates the second time, and with `early: true` its first question goes with the very first packet:

```
let memory = quic.memory(1_000)          // servers that are remembered
let who = quic.Client(protocols: ["cafe"], memory: memory, early: true)
```

Coming back shows no certificates, so the client looks again at the ones it remembers, with its own `roots`, `name` and `check`, before it sends anything. So several clients can share a memory, and one with stricter rules doesn't inherit what another accepted.

The server says `early: true` too. **Early data can be sent twice**: somebody on the way records it and sends it again, and no protocol can keep that from working against another server with the same keys. So:

- it's off on both sides until you turn it on;
- this server takes each ticket once within `early_window`, and answers a second one with a normal handshake;
- `piece.early` and `Incoming.early` say what may be a repetition: only do with it what does no harm twice;
- `quic.web` sends only GET, HEAD and OPTIONS early, never a POST.

When a server's own rules changed since (`early_note`, and for HTTP/3 its settings), it doesn't take early data that counted on the old ones. Refused early data is sent again by itself, as normal data.

Several servers behind one address need the same `ticket_key` (32 bytes) in `Server`, or a client that meets another one starts from the beginning. Without it, keys are made here and changed every day.

## Another network

When a phone goes from Wi-Fi to its other network, its packets come from another address. The server checks the new way with a question that only somebody there can answer, sends little until then, and goes on. Programs notice nothing. A client can also do it on purpose:

```
let way = conn.try_way(quic.Place(address: "192.0.2.7"))   // fails when nothing comes back
conn.use_way(way)
```

`try_way_to(place, host, port)` tries another address of the server. A server says with `preferred: ["203.0.113.7:4433"]` where clients should go on to. `migration: false` in a server's settings refuses such moves.

## Certificates

| | |
|---|---|
| `quic.identity_files(certs, key)`, `quic.identity(certs, key)` | A certificate with those above it, and its key, as PEM. Fails when they don't belong together. |
| `quic.system_roots()` | The authorities that this computer trusts. |

A server with several `identities` shows the one for the name that the client asks for. **Clients with certificates**: `clients: "known"` lets nobody in without one from an authority in `roots`; `"asked"` checks it when there is one; `check` looks once more. `report().certificates` says who it is.

## Failures

They have the kinds that BinX has everywhere: `Unavailable` for a line that is gone, `Invalid`, `NotFound`, `Conflict`.

| | |
|---|---|
| `quic.app_code(e)` | The number that the other side's program gave when it closed or cut a stream, or `none`. |
| `quic.timed_out(e)` | Whether it only took too long. |
| `quic.h3_code(e)` | HTTP/3's own number, or `none`. |

## Limits

Anybody can send UDP to a server, from an address that isn't theirs. So nothing that a stranger does is without a limit. Each is a setting, in `Server`, `Settings` or `Site`:

```
quic.Server(max_connections: 50_000, per_visitor: 1_000, settings: quic.Settings(max_streams: 500))
```

| Setting of `Server` | Limit | Why, and when to change it |
|---|---|---|
| `max_connections` | 10,000 | Each takes memory. Raise it with the memory that you have. |
| `max_handshakes` | 1,000 | A handshake costs a signature. More than this at once is a flood, or a very large server. |
| `retry_after` | 100 | From so many unfinished handshakes on, everybody first proves its address, which costs an honest client one round trip and stops made-up addresses. 0: always. |
| `per_visitor` | 100 | Connections from one address (for IPv6 a /64, which is one customer). Raise it when many people come through one address, as from an office. 0: any number. Some IPv6 customers have a /48, which is 65,536 of those networks: all of them together have the places of four visitors, but at most half of `max_connections`, and never less than one visitor. |
| `private_addresses` | `false` | Whether that also counts for addresses such as 10.x and 127.x. Turn it on when strangers can come from there. A balancer that hides addresses needs a higher `per_visitor`. |
| `max_waiting` | 128 | Connections that wait for `accept`. |
| `max_early`, `early_window` | 100,000 bytes, 10 s | Early data before anybody is known, and how old it may be. |
| `retry_life`, `token_life`, `tickets` | 15 s, 1 day, 2 | How long proofs of an address hold, and how many tickets each client gets. |

| Setting of `Settings` | Limit | Why, and when to change it |
|---|---|---|
| `handshake_timeout` | 10 s | Somebody who begins and stops. |
| `idle_timeout` | 30 s | Somebody who is gone. Together with `keep_alive` for connections that are quiet for long. |
| `max_streams`, `max_one_way_streams` | 100 each | Work at the same time for one client. |
| `stream_window`, `max_stream_window` | 512 KB, 6 MB | Bytes of a stream that wait to be read. It begins with the first and grows only while the program reads fast. |
| `window`, `max_window` | 768 KB, 15 MB | The same for a connection: the most memory that a client can fill. Lower `max_window` for many clients in little memory; raise both for fast lines over long distances. |
| `send_buffer` | 1 MB | What `write` takes for a stream before it waits. A client that takes nothing can make a server hold this for each of its streams: with 100, about 125 MB, until `send_time` is over. Lower it, or `max_streams`, for many clients in little memory. |
| `max_holes` | 1,000 | Pieces of a stream that arrive before the ones in front of them: many tiny ones would cost much more than their bytes. |
| `max_handshake` | 64 KB | One message of the handshake. Only a very long chain of certificates needs more. |
| `max_ids` | 8 | Ids that the other side has ready. |
| `max_datagrams` | 256 | Messages that wait; the oldest go first. |

| Setting of `Site` (and `Web`) | Limit | Why, and when to change it |
|---|---|---|
| `max_head` | 64 KB (256 KB) | Headers. More is a 431. |
| `max_body` | 16 MB (64 MB) | A body that is kept in memory, unpacked too. More is a 413. Large uploads belong to `incoming`, which keeps nothing. |
| `max_kept` | 32 MB (none) | The bodies that one connection has in memory at once, for `handler` and `read_all`, until each request is answered. Without it, 100 requests at once with 16 MB each would be 1.6 GB, from one connection. See [Memory](#memory-of-bodies). |
| `max_kept_in_all` | a quarter of the memory | The same for all connections of the port together, of which one visitor gets a quarter. Without it, 100 connections with 32 MB each would be 3.2 GB, and any number of visitors any number of times that. |
| `head_time` | 10 s | All headers of a request. `Web` has `answer_time`, 60 s, for all headers of an answer. |
| `body_time`, `send_time` | 60 s each | Waiting for the next part of a body, and for the other side to take the next part of what it's sent. |
| `slowest` | 500 | Bytes a second that have to move during those times. See [Slow clients](#slow-clients). |
| `table`, `blocked` | 4,096 bytes, 16 | Headers that a client makes the server remember, and requests that wait for them. |

### Slow clients

A client that moves one byte now and then only wants to keep its place, and the answer in the server's memory. So time alone isn't the limit: **while the server waits for a client, each stretch of `body_time` or `send_time` has to move at least `slowest` bytes a second, or the rest.** With the usual numbers that's 30 KB in each minute.

- What counts is what the client really has: the bytes that it confirmed, not those that were only handed to a buffer.
- It's looked at when a stretch is over. Then a new one begins, and nothing is carried over to it. Whoever goes silent is out after one to two of them.
- A large answer may take hours, as long as it moves.
- The time that your handler works, sleeps or asks a database doesn't count.
- All requests of a connection share its line. One that has to wait for the others isn't slow, as long as the connection moves enough. An answer that the client doesn't let in counts by itself.
- Whoever is too slow with a body gets a 408, and `read` fails. An answer that isn't taken is cut, so that it never looks complete, and `write` fails. Only that request ends, not the connection.

| You have | Change |
|---|---|
| Clients on very slow lines | A lower `slowest`. 0 is any speed: only silence for a whole stretch ends it. |
| A body that stays open and brings something now and then | `r.any_speed()` in its handler. After a CONNECT that's how it is anyway: there, only `body_time` counts. |
| Clients that play what they get, and have minutes of it in store | A longer `send_time`. A client tells the server that it has room again only after it has read a good part of its window, a quarter of it or a half. Until then it looks as if it took nothing. |
| Large answers, and little memory | `incoming` or `http.stream`, which write in pieces. |

`receive_capsule`, `receive_message(0)` and what you do with `stream()` have no such limit: see [Streams and slow strangers](#streams-and-slow-strangers). `Web` has the same rule for servers, for a body that is read whole (`get`, `send`, `read_all`) and for a question that is sent. With `read()`, only silence counts, because an answer may be one that brings news now and then.

### Memory of bodies

A body for a plain handler, or for `read_all`, is in memory until its request is over. So there are three limits:

| For | Limit | With 16 GB of memory |
|---|---|---|
| One connection | `max_kept` | 32 MB |
| One visitor, over all connections | A quarter of `max_kept_in_all`. All networks of one IPv6 customer (a /48) together: half. | 1 GB, 2 GB |
| Everybody together | `max_kept_in_all`: a quarter of the memory of the machine, or of the container | 4 GB |

- **Without room, the answer is a 503** with `Retry-After: 1`, and `read_all` fails. It's a clear "no" instead of a wait: bodies that wait half read would hold up the ones that everybody waits for.
- **One body of `max_body` always has room** in the part of its connection and in that of its visitor, also when that part is less. Only when all of the room is taken does it get a "no" too.
- **What somebody only announces takes nothing from others.** In the two shared limits, bytes count when they are here. Within its own connection, a request that says its length takes that room at once, so it hears the "no" before it has sent anything.
- **The room is free again** when the request is over, was cut, or its handler crashed. A handler that goes on after its client has left still holds its body, so that counts until it's done.
- **Visitors are counted as in `per_visitor`:** private addresses only with `private_addresses`. Behind a balancer that hides addresses, only the limit for everybody counts.

Raise `max_kept_in_all` on a server that takes many large uploads and does little else, and `max_kept` when honest clients send many large files at once. Or let `incoming` read those in pieces, which keeps nothing. Lower both for a program that needs its memory for other things: while a body is put together it can take up to three times its size for a moment. 0 is any number.

```
quic.Site(app.answer, max_body: 100_000_000, max_kept: 200_000_000, max_kept_in_all: 4_000_000_000)
```

- **The container's limit** is what Linux says in `/sys/fs/cgroup`. When a sandbox hides that file, the program counts with 4 GB of memory at most, which makes 1 GB for all bodies. Then, or when a limit is set further up (a systemd unit, for example), it's better to give a number yourself.
- **Each port has its own room.** With `quic.serve`, the server over TCP has another one.
- **Your answers don't count.** What a handler returns is in memory until the client has it. Large ones belong to `incoming` or `http.stream`.

These have no setting, because the protocol fixes them or nobody honest comes near: before an address is proven, a server sends at most three times what came from there; a connection keeps at most 256 packets that it had no time for; packets with more than 64 gaps between them aren't all remembered; at most 4 ways to the other side are tried at once.

## Security

- **TLS 1.3**, written in BinX over the standard library's algorithms: AES-128-GCM, AES-256-GCM and ChaCha20-Poly1305; X25519 together with ML-KEM-768 first, so that what is recorded today can't be read with a quantum computer later, then X25519, P-256 and P-384. Nothing older can be turned on.
- **Certificates are always checked**: chain, dates, name and use, by the package [x509](https://github.com/binx-packages/x509). `roots` and `check` make it stricter or point to your own authority.
- **Keys change** by themselves, long before an algorithm's limit (`new_keys_after`), and too many forged packets end the connection.
- **Secrets never show** in failures or when a value is printed, and are compared in constant time. `key_log` writes them on purpose, for Wireshark: never in production.
- **P-256 and P-384 key exchange** isn't in the standard library yet, so it's in [curves/](curves), with complete formulas and no decision that depends on a secret. No independent expert has looked at it, nor at the rest of this package.
- **Headers of HTTP/3** are checked by the rules that keep one request from hiding in another: no line breaks, no `connection`, one `content-length` that has to be right.

## All other settings

| Setting of `Settings` | | If you say nothing |
|---|---|---|
| `keep_alive` | Milliseconds of silence after which something is sent, so that the line stays open. | 0, off |
| `congestion` | How fast to send: `"cubic"`, `"newreno"`, `"bbr"` (for lines that lose packets anyway), `"prague"` (for networks that mark early). | `"cubic"` |
| `own_congestion` | A way of your own: anything that implements `quic.Congestion`. | |
| `first_packets` | Packets that leave before anything is known about the line. | 10 |
| `fair` | Streams of the same urgency take turns. | `true` |
| `packet_threshold`, `time_threshold` | When a packet counts as lost: so many packets later, or so many eighths of a round trip. | 3, 9 |
| `first_rtt` | Milliseconds that a round trip is thought to take at first. | 333 |
| `collapse_after` | How many timeouts in a row mean that the line is closed. | 3 |
| `first_mtu`, `max_mtu`, `find_mtu`, `mtu_again` | Sizes of packets: it begins with 1,200 bytes and finds out whether larger ones get through; seconds until it tries again. | 1,200, 1,452, `true`, 600 |
| `hide_sizes` | Fills every packet, so that sizes say nothing. Costs bandwidth. | `false` |
| `pacing` | Spreads packets over the round trip. | `true` |
| `ecn` | Lets the network mark packets instead of losing them. | `true` |
| `ack_every`, `ack_delay` | An answer after so many packets or milliseconds. | 2, 25 |
| `ask_ack_every` | Asks the other side to answer only after so many. | 0, off |
| `migration`, `preferred` | [Another network](#another-network). | `true` |
| `spin` | Lets the network measure round trips. | `false` |
| `grease` | Sends numbers without a meaning now and then, so that nothing on the way gets used to one. | `true` |
| `qlog` | [Looking inside](#looking-inside). | |

## Looking inside

`conn.report()` has the `stage`, `version`, `number`, `address` and `local_address`, `protocol`, `name`, `suite`, `group`, `resumed`, `early`, `certificates`; the round trips in microseconds (`latest_rtt`, `rtt`, `rtt_variance`, `min_rtt`); `window`, `in_flight`, `mtu`, `max_message`, `messages_waiting`, `keeps_parts`, `ecn`; and `counters` with packets, bytes and datagrams that were sent, received, lost and dropped, and changes of keys.

`endpoint.totals()` counts for the whole port: `connections` and `handshakes` now, and `accepted`, `refused`, `retried`, `strangers`, `dropped` since the start.

`settings: quic.Settings(qlog: fn(line: String) { ... })` gets a line of JSON for each packet and decision, which [qvis](https://qvis.quictools.info) and other tools read. It names addresses and sizes, never what was said.

## What isn't here

- **WebSockets over HTTP/3** in a route of `http`: BinX's standard library has no way yet to give such a route its connection. A route that upgrades gets a 501; browsers then use the server over TCP. `Incoming` with `protocol == "websocket"` gives you the stream itself.
- **Server push** of HTTP/3: browsers don't take it any more. A server that pushes is told no.
- **WebTransport**, a protocol above this one. What it needs is here: CONNECT, datagrams, capsules and `other_streams`.
- **Several networks at the same time** for one connection. It uses one, and changes.
- **Windows**.

## Speed

The same work with this package, with quinn 0.11 and h3, and with quic-go 0.67 and its http3: each its own client and server, on one Mac (M1), one after the other, five turns. The best and the middle of each:

| | binx | binx tuned | Rust (quinn, h3) | Go (quic-go) |
|---|---|---|---|---|
| one stream to the server, MB/s | 57 / 56 | 62 / 61 | 9 / 9 | 9 / 9 |
| one stream from the server, MB/s | 11 / 11 | 12 / 11 | 10 / 9 | 10 / 9 |
| 64 streams at once, MB/s | 57 / 55 | 59 / 59 | 10 / 9 | 9 / 9 |
| new connections a second | 1,684 / 1,545 | 1,683 / 1,600 | 838 / 834 | 1,229 / 1,213 |
| small HTTP/3 requests a second, 64 at once | 13,356 / 13,058 | 13,309 / 12,993 | 13,039 / 12,809 | 13,641 / 12,706 |
| memory of a quiet connection at the server, KB | 46 / 62 | 61 / 62 | 48 / 49 | 69 / 71 |

**Read these with care.** On that day macOS took about 110 µs to send one packet from a socket that may send anywhere, and 6 µs from one that is tied to one other side. Any program shows that there, and all three were slowed down by it. A client of this package ties its socket to the server: without that, it sent 9 MB a second like the others. A server can't, so the other direction is close. On a healthy Mac, or on Linux, all numbers are higher and the distances are others. They weren't measured there yet.

The seconds of CPU that the same work took, client and server together, depend less on that (measured once each):

| | binx | Rust | Go |
|---|---|---|---|
| 64 MB to the server | 1.1 | 4.5 | 7.3 |
| 64 MB from the server | 3.6 | 4.7 | 7.5 |
| 20,000 small requests | 2.1 | 2.5 | 2.7 |
| 500 connections | 0.8 | 1.1 | 1.1 |

Where this package isn't ahead: a quiet connection takes more memory than quinn's, because each has a process and a queue of its own; and of those 2.1 seconds for small requests 1.0 are its own work, against 0.65 of quinn's and h3's, so that they may well be faster where sending is cheap.

"Tuned" is the same program built with `--profile rust`, `fast: true` and wide windows from the start. It makes little difference: use the package as it comes. Your own numbers: [bench/run.sh](bench/run.sh).

## Tests

`./test.sh` runs everything with every line covered. [interop/run.sh](interop/run.sh) puts quic-go (with http3) and quinn (with h3) on the other side, as client and as server, also through a network that loses, doubles and swaps packets. The examples of RFC 9001, 9369, 8448 and 9204 are tests. `FUZZ=100000 SEED=7 ./test.sh fuzz` sends damaged and hostile bytes to everything that reads them.

## License

Apache-2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).
