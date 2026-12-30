# What this package has, beside its equivalents

The features of quic-go 0.67 with its `http3`, and of quinn 0.11 with h3 0.0.9, as they were when this was written. ✓ is there, – isn't. The last column says how to use it here, or why it's missing.

## Transport

| | quic-go | quinn | quic | Here |
|---|---|---|---|---|
| Version 1 (RFC 9000) | ✓ | ✓ | ✓ | |
| Version 2 (RFC 9369) | ✓ | – | ✓ | `versions` |
| Choice of versions, and asking again | ✓ | ✓ | ✓ | `Client.versions`, `Place.tell_versions` |
| Check against a forced older version (RFC 9368) | ✓ | – | ✓ | always |
| Streams with two directions and with one | ✓ | ✓ | ✓ | `open`, `open_one_way`, `accept` |
| Windows for streams and connections that grow | ✓ | – (fixed) | ✓ | `stream_window` ... `max_window` |
| Other limits while it runs | – | ✓ | ✓ | `let_in`, `widen`, `hold` |
| New streams only when the program says so | ✓ | – | ✓ | `release_streams`, `release` |
| Urgency, taking turns | ✓ | ✓ | ✓ | `prioritize`, `fair` |
| Reading ahead | ✓ | – | ✓ | `look` |
| Reading in the order of arrival | – | ✓ | ✓ | `read_any` |
| Writing only what there's room for | ✓ | ✓ | ✓ | `try_write` |
| Giving up a stream, refusing one | ✓ | ✓ | ✓ | `reset`, `stop`, `stopped` |
| Giving up a stream, with a first part that arrives | ✓ | – | ✓ | `reset_after` |
| Knowing that all arrived | – | ✓ | ✓ | `arrived`, `settle` |
| Time limits | ✓ | – (from outside) | ✓ | every `..._within` |
| Messages that may get lost (RFC 9221) | ✓ | ✓ | ✓ | `send_message` |
| 0-RTT | ✓ | ✓ | ✓ | `early` |
| Early data once for each ticket | – (left to the program) | ✓ (rustls) | ✓ | `early_window` |
| Coming back without certificates | ✓ | ✓ | ✓ | `quic.memory` |
| Retry | ✓ | ✓ | ✓ | `retry_after`, `decide` |
| Tokens for the next time | ✓ | ✓ | ✓ | `token_life` |
| Refusing, ignoring, asking by visitor | ✓ | ✓ | ✓ | `decide`, `settings_for` |
| Connections for each visitor, and for all networks of one IPv6 customer | – | – | ✓ | `per_visitor` |
| Going on from another address | ✓ | ✓ | ✓ | by itself; `migration` |
| Trying another way on purpose | ✓ | – (another socket) | ✓ | `try_way`, `use_way` |
| Address that a server prefers | – | ✓ | ✓ | `preferred` |
| Several ids, their size, ids of one's own | ✓ | ✓ | ✓ | `id_size`, `make_id` |
| Stateless reset | ✓ | ✓ | ✓ | `reset_key` |
| Finding the size of packets | ✓ | ✓ | ✓ | `find_mtu`, `max_mtu` |
| Noticing that large packets don't get through any more | – | ✓ | ✓ | by itself |
| Packets of one size | – | ✓ | ✓ | `hide_sizes` |
| ECN | ✓ | ✓ | ✓ | `ecn` |
| Many packets with one call: sending | ✓ (Linux) | ✓ | ✓ | Linux; macOS with `fast` |
| Many packets with one call: receiving | ✓ | ✓ | ✓ | |
| Fewer answers on request (ACK_FREQUENCY) | ✓ | ✓ | ✓ | `ask_ack_every` |
| Keep alive, idle and handshake timeouts | ✓ | ✓ | ✓ | |
| NewReno | ✓ | ✓ | ✓ | `congestion` |
| Cubic | – | ✓ | ✓ | |
| BBR | – | ✓ | ✓ | |
| Prague (L4S) | ✓ (experimental) | – | ✓ | |
| Congestion control of one's own | – | ✓ | ✓ | `own_congestion` |
| Spreading packets (pacing) | ✓ | ✓ | ✓ | `pacing` |
| Settings of loss detection | – | ✓ | ✓ | `packet_threshold` ... |
| Spin bit | – | ✓ | ✓ | `spin`, off unless turned on |
| Unknown numbers on purpose, the fixed bit (RFC 9287) | – | ✓ | ✓ | `grease` |
| Client and server on one port | ✓ | ✓ | ✓ | `quic.endpoint` |
| Other protocols on the port | ✓ | – | ✓ | `receive_other`, `send_other` |
| Moving an endpoint to another socket | – | ✓ | ✓ | `try_way` for each connection |
| Numbers about a connection | ✓ | ✓ | ✓ | `report`, `totals` |
| qlog | ✓ | ✓ | ✓ | `qlog` |
| Closing with a code, waiting for the end | ✓ | ✓ | ✓ | `close`, `wait_closed` |
| A clock and random numbers of one's own, for tests | – | ✓ | – | The tests run `transport/` without a network, with a clock of theirs. |

## TLS

| | quic-go | quinn | quic | Here |
|---|---|---|---|---|
| AES-128-GCM, AES-256-GCM, ChaCha20-Poly1305 | ✓ | ✓ | ✓ | `suites` |
| X25519MLKEM768, X25519, P-256, P-384 | ✓ | ✓ | ✓ | `groups` |
| P-521 | ✓ | – | – | nobody asks for it, and it needs a curve that isn't written |
| ALPN | ✓ | ✓ | ✓ | `protocols` |
| Several certificates, by name | ✓ | ✓ | ✓ | `identities` |
| Certificates of clients | ✓ | ✓ | ✓ | `clients`, `roots` |
| A check of one's own | ✓ | ✓ | ✓ | `check` |
| The system's authorities | ✓ | ✓ (a feature) | ✓ | |
| Secrets for Wireshark | ✓ | ✓ | ✓ | `key_log` |
| Bytes that both sides know | ✓ | ✓ | ✓ | `exported` |
| Changing keys | ✓ | ✓ | ✓ | by itself; `new_keys` |
| Encrypted Client Hello | ✓ (Go's TLS) | ✓ (client, experimental) | – | not yet: the standard library has no HPKE |
| Lists of revoked certificates, OCSP | – / by hand | ✓ (lists) | – | `check` gets the certificates |

## HTTP/3

| | http3 | h3 | quic | Here |
|---|---|---|---|---|
| Client and server | ✓ | ✓ | ✓ | `quic.web`, `quic.site` |
| The handlers of the usual web server | ✓ | – | ✓ | `Site.handler` |
| HTTPS and HTTP/3 with one call | ✓ | – | ✓ | `quic.serve` |
| Alt-Svc | ✓ | – | ✓ | `alt_svc`, `announced` |
| Bodies in pieces, both ways | ✓ | ✓ | ✓ | `Incoming`, `Exchange` |
| Trailers | ✓ | ✓ | ✓ | `finish_with`, `trailers` |
| Answers before the answer (100, 103) | ✓ | – | ✓ | `inform`, `next_head` |
| QPACK without a table | ✓ | ✓ | ✓ | |
| QPACK with a table | – | – | ✓ | `table`, `compress` |
| CONNECT, and for other protocols | ✓ | ✓ | ✓ | `connect`, `protocol` |
| Datagrams of requests (RFC 9297), capsules | ✓ | ✓ (datagrams) | ✓ | `send_message`, `send_capsule` |
| Priorities (RFC 9218) | ✓ | – | ✓ | `prioritize`, by itself from the header |
| Goodbye that lets requests finish | ✓ | ✓ | ✓ | `stop(seconds)` |
| Limits for headers, times | ✓ | ✓ (headers) | ✓ | `max_head`, `head_time` ... |
| Clients that are too slow | – | – | ✓ | `slowest`, `any_speed` |
| Bodies in memory: for one connection, one visitor, the whole server | – | – | ✓ | `max_kept`, `max_kept_in_all` |
| Early requests, only harmless ones | ✓ | – | ✓ | `early` |
| Connections that are kept and shared | ✓ | – | ✓ | `quic.web` |
| Only over a connection that is open | ✓ | – | ✓ | `Ask.only_open` |
| gzip by itself | ✓ | – | ✓ | `Web.gzip` |
| Redirects | ✓ (net/http) | – | ✓ | `redirects` |
| Settings and streams of extensions | ✓ | ✓ | ✓ | `more_terms`, `other_streams` |
| HTTP/3 over a connection of one's own | ✓ | ✓ | ✓ | `speak_to`, `attend` |
| WebTransport | another package | another package | – | what it needs is here |
| WebSockets in a route | – | – | – | the standard library can't give a route its stream yet |
| Server push | – | – | – | browsers don't take it any more |
