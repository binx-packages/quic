"""Takes the numbers out of RFC 8448 (rfc8448.txt, from rfc-editor.org) for the tests.

    python3 -I tools/rfc8448.py rfc8448.txt > tests/data/rfc8448.json
"""

import json
import re
import sys

steps = []
section = ""
field = None
for line in open(sys.argv[1]).read().split("\n"):
    # The feet and heads of pages.
    if re.match(r"^(Thomson|RFC 8448)", line) or "\f" in line:
        continue
    if m := re.match(r"^(\d)\.  ", line):
        section = m.group(1)
    if m := re.match(r"^   \{(\w+)\}  (.*)", line):
        steps.append((section, m.group(1), m.group(2), {}))
        field = None
        continue
    if not steps:
        continue
    fields = steps[-1][3]
    if m := re.match(r"^      ([A-Za-z][\w \-]*?) \(\d+ octets?\):  ?([0-9a-f ]*)$", line):
        field = m.group(1)
        fields[field] = m.group(2).replace(" ", "")
    elif field and re.match(r"^ {6,}[0-9a-f]{2}( [0-9a-f]{2})*\s*$", line):
        fields[field] += line.replace(" ", "").strip()

wanted = {
    "3": [
        ("client", "construct a ClientHello", "ClientHello", "hello"),
        ("server", "construct a ServerHello", "ServerHello", "answer"),
        ("server", 'extract secret "handshake"', "IKM", "shared"),
        ("server", 'derive secret "tls13 c hs', "expanded", "client_handshake"),
        ("server", 'derive secret "tls13 s hs', "expanded", "server_handshake"),
        ("server", "construct an EncryptedExtensions", "EncryptedExtensions", "extensions"),
        ("server", "construct a Certificate handshake", "Certificate", "certificate"),
        ("server", "construct a CertificateVerify", "CertificateVerify", "verify"),
        ("server", "construct a Finished", "Finished", "server_finished"),
        ("server", 'derive secret "tls13 c ap', "expanded", "client_main"),
        ("server", 'derive secret "tls13 s ap', "expanded", "server_main"),
        ("server", 'derive secret "tls13 exp', "expanded", "exporter"),
        ("client", "construct a Finished", "Finished", "client_finished"),
        ("client", 'derive secret "tls13 res', "expanded", "resume"),
        ("server", "generate resumption", "expanded", "known"),
        ("server", "construct a NewSessionTicket", "NewSessionTicket", "ticket"),
    ],
    "4": [
        ("client", "send handshake record", "payload", "hello"),
        ("client", "calculate PSK binder", "finished", "binder"),
        ("client", 'derive secret "tls13 c e', "expanded", "early"),
        ("server", "construct a ServerHello", "ServerHello", "answer"),
    ],
}

out = {}
for section, list_ in wanted.items():
    for who, start, field, name in list_:
        found = [s for s in steps if s[0] == section and s[1] == who and s[2].startswith(start)]
        out[{"3": "first_", "4": "second_"}[section] + name] = found[0][3][field]
print(json.dumps(out, indent=1))
