import sys

IMG = "disk360_retry.img"
BAD_LBAS = [647, 700]

BPS = 512
FAT_LBA = 1
FAT_SECTORS = 2
ROOT_LBA = 3
ROOT_SECTORS = 7
DATA_LBA = 10
SPC = 2

def fat12_get(fat, n):
    i = n + (n // 2)
    if i + 1 >= len(fat):
        return 0xFFF
    v = fat[i] | (fat[i+1] << 8)
    if n & 1:
        return (v >> 4) & 0xFFF
    return v & 0xFFF

def name83(e):
    raw = e[0:11]
    name = raw[0:8].decode("ascii", "replace").rstrip()
    ext = raw[8:11].decode("ascii", "replace").rstrip()
    return name + ("." + ext if ext else "")

def cluster_to_lbas(c):
    start = DATA_LBA + (c - 2) * SPC
    return list(range(start, start + SPC))

def chain_for(fat, start):
    out = []
    seen = set()
    c = start
    while 2 <= c < 0xFF8 and c not in seen:
        seen.add(c)
        out.append(c)
        c = fat12_get(fat, c)
    return out

with open(IMG, "rb") as f:
    img = f.read()

fat = img[FAT_LBA*BPS:(FAT_LBA+FAT_SECTORS)*BPS]
root = img[ROOT_LBA*BPS:(ROOT_LBA+ROOT_SECTORS)*BPS]

entries = []
for off in range(0, len(root), 32):
    e = root[off:off+32]
    if e[0] == 0x00:
        break
    if e[0] == 0xE5:
        continue
    attr = e[11]
    if attr == 0x0F:
        continue
    if attr & 0x08:
        continue

    start = int.from_bytes(e[26:28], "little")
    size = int.from_bytes(e[28:32], "little")
    if start < 2:
        continue

    entries.append((name83(e), start, size))

print("Files:")
for name, start, size in entries:
    ch = chain_for(fat, start)
    lbas = []
    for c in ch:
        lbas.extend(cluster_to_lbas(c))

    hits = [lba for lba in BAD_LBAS if lba in lbas]
    mark = "  <-- owns bad LBA(s) " + ",".join(map(str, hits)) if hits else ""
    print(f"{name:12s} start={start:4d} size={size:6d} clusters={len(ch):4d} lba_range={lbas[0] if lbas else -1}-{lbas[-1] if lbas else -1}{mark}")
