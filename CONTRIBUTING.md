# Contributing to quic

Thanks for helping! quic is BinX's package for QUIC and HTTP/3, clients and servers.

## Reporting a problem or an idea

Questions and open-ended ideas go to the [discussions board](https://github.com/orgs/binx-lang/discussions), shared by every BinX repository. For a bug or a concrete change, use the issue forms: they ask for what's needed to act on it. A program that shows the problem with a client and a server of its own on 127.0.0.1 is the best report there is. Never paste a private key, a file of `key_log` or the names of your servers. Search the issues first; it may already be there. A security problem (a certificate accepted that isn't right, a secret that shows, more bytes sent to an unproven address than came from it, a crash, a hang or endless memory on hostile bytes) goes to GitHub's private [Report a vulnerability](https://github.com/binx-packages/quic/security/advisories/new) form, never a public issue.

## Pull requests

Every change comes with a test, and `./test.sh` passes: it runs the tests and requires every line of the package to run. Format with `binx fmt`, and say what changed in the README. A fixed bug gets a test that fails without the fix.

Four rules come before all others:

- **What comes from the other side may be anything.** Every length and count is checked before memory is taken, and what makes no sense is dropped or ends the connection with a code, never a crash, a hang or endless memory. `tests/foul_test.bx`, `tests/tls_foul_test.bx`, `tests/web_foul_test.bx` and `tests/fuzz_test.bx` are where such peers live; something new that reads bytes gets a place in the last one.
- **A limit is on from the start**, has a setting, and stands in the README with the reason for it.
- **A secret never shows**, in a failure or anywhere else, and is compared with `crypto.equal`. No calculation asks about a part of a secret. Certificates are checked, and no setting turns that off.
- **The tests touch nothing of yours.** Whatever they start listens on 127.0.0.1, on ports from 21000 to 21999.

Where things go: each folder is a topic, and `quic.bx` is only the door.

| | |
|---|---|
| `wire/` | How numbers, packets and frames are written. |
| `protection/`, `curves/`, `tls/` | Keys of packets, the exchange of keys, the handshake. |
| `transport/` | One connection, without a network or a clock: bytes and the time go in, bytes come out. |
| `congestion/` | How fast to send. |
| `endpoint/`, `c/` | Real ports, and connections as programs hold them. |
| `h3/` | HTTP/3 and its headers. |
| `tools/` | Makes the tables of `h3/tables.bx`. |

**A change to what is sent or read** goes through `interop/run.sh` too, which needs Go and Rust. **A change that touches speed** comes with the numbers of `bench/run.sh` before and after.

For anything bigger than a fix, open an issue first. One pull request per change.

Everything else (how to behave, what makes a good change) is in the [BinX contributing guide](https://github.com/binx-lang/compiler/blob/main/CONTRIBUTING.md).

## License of contributions

This repository is licensed under the [Apache License, Version 2.0](LICENSE). By sending a pull request, you agree that your contribution is licensed the same way (section 5 of the license), including its patent grant. Only send code you wrote yourself, or code whose license allows it.
