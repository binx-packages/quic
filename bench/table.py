"""The best and the middle of what run.sh measured: table.py all.txt"""
import statistics
import sys

times = {}
for line in open(sys.argv[1]):
    what, who, took = line.strip().split("|")
    if took.startswith("failed") or not took:
        print(f"{who}, {what}: {took or 'nothing'}")
        continue
    times.setdefault(what, {}).setdefault(who, []).append(float(took))

names = {
    "one": ("one stream to the server, MB/s", lambda ms: f"{64_000 / ms:,.0f}"),
    "down": ("one stream from the server, MB/s", lambda ms: f"{64_000 / ms:,.0f}"),
    "many": ("64 streams at once, MB/s", lambda ms: f"{64_000 / ms:,.0f}"),
    "connect": ("new connections a second", lambda ms: f"{500_000 / ms:,.0f}"),
    "requests": ("small HTTP/3 requests a second", lambda ms: f"{20_000_000 / ms:,.0f}"),
    "hold": ("memory of a quiet connection, KB", lambda kb: f"{kb / 1000:,.0f}"),
}
print("\n| best / middle | binx | binx tuned | rust (quinn, h3) | go (quic-go) |\n|---|---|---|---|---|")
for what, (name, told) in names.items():
    if what not in times:
        continue
    cells = []
    for who in ("binx", "tuned", "rust", "go"):
        got = times[what].get(who)
        cells.append(f"{told(min(got))} / {told(statistics.median(got))}" if got else "-")
    print(f"| {name} | " + " | ".join(cells) + " |")
