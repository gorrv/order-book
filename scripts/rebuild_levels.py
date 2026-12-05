#!/usr/bin/env python3
"""An independent check on the order book.

Reads a Nasdaq TotalView-ITCH 5.0 file on standard input and rebuilds the books of the
named stocks up to a time of day, using nothing but a dictionary of orders. It shares no
code with the C++ order book. It then prints every price level, one per line:

    SYMBOL  B|S  price  shares

`ob_itch --levels-at` prints the same thing from the real order book, so the two outputs
can be sorted and compared. If they are identical, two unrelated programs agree on the
state of the book at that moment.

    gzip -dc data/20190730.BX_ITCH_50.gz | python3 scripts/rebuild_levels.py 12:00:00 SPY AAPL
"""
import collections
import struct
import sys

h, m, s = (int(part) for part in sys.argv[1].split(":"))
stop_at = (h * 3600 + m * 60 + s) * 1_000_000_000
wanted = {(name + " " * 8)[:8].encode(): name for name in sys.argv[2:]}

data = sys.stdin.buffer.read()
u16 = struct.Struct(">H").unpack_from
u32 = struct.Struct(">I").unpack_from
u64 = struct.Struct(">Q").unpack_from

symbol_of = {}  # the day's locate code for each wanted stock
orders = {}     # order reference -> [symbol, side, price, shares left]

at = 0
while at + 2 <= len(data):
    size = u16(data, at)[0]
    b = at + 2            # where this message's body starts
    at = b + size
    kind = chr(data[b])
    if int.from_bytes(data[b + 5:b + 11], "big") > stop_at:
        break

    if kind == "R":  # stock directory: which locate code means which symbol today
        name = data[b + 11:b + 19]
        if name in wanted:
            symbol_of[u16(data, b + 1)[0]] = wanted[name]
        continue
    symbol = symbol_of.get(u16(data, b + 1)[0])
    if symbol is None:
        continue

    if kind in "AF":  # add
        orders[u64(data, b + 11)[0]] = [symbol, chr(data[b + 19]), u32(data, b + 32)[0], u32(data, b + 20)[0]]
    elif kind in "ECX":  # executed, executed at another price, partly cancelled
        ref = u64(data, b + 11)[0]
        orders[ref][3] -= u32(data, b + 19)[0]
        if orders[ref][3] == 0:
            del orders[ref]
    elif kind == "D":  # deleted
        del orders[u64(data, b + 11)[0]]
    elif kind == "U":  # replaced: same stock and side, new number, price and size
        old = orders.pop(u64(data, b + 11)[0])
        orders[u64(data, b + 19)[0]] = [old[0], old[1], u32(data, b + 31)[0], u32(data, b + 27)[0]]

levels = collections.Counter()
for symbol, side, price, shares in orders.values():
    levels[(symbol, side, price)] += shares
for (symbol, side, price), shares in sorted(levels.items()):
    print(symbol, side, price, shares)
