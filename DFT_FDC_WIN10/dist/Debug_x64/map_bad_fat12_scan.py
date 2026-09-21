IMG = "disk360_retry.img"
BAD_LBAS = [647, 700]

BPS = 512
SPC = 2
DATA_LBA = 10
FAT_OFFSETS = [512, 511, 513, 1024]   # try likely alignments
FAT_BYTES = 2048

def fat12_get(fat, n):
    i = n + (n // 2)
    if i + 1 >= len(fat):
        return 0xFFF
    v = fat[i] | (fat[i + 1] << 8)
    return ((v >> 4) & 0xFFF) if (n & 1) else (v & 0xFFF)

def name83(e):
    name = e[0:8].decode("ascii", "replace").rstrip()
    ext = e[8:11].decode("ascii", "replace").rstrip()
    return name + ("." + ext if ext else "")

def cluster_to_lbas(c):
    start = DATA_LBA + (c - 2) * SPC
    return [start, start + 1]

def chain_for(fat, start):
    out = []
    seen = set()
    c = start
    while 2 <= c < 0xFF8 and c not in seen and len(out) < 1000:
        seen.add(c)
        out.append(c)
        c = fat12_get(fat, c)
    return out

def parse_root(img, root_start):
    entries = []
    for off in range(root_start, min(root_start + 4096, len(img)), 32):
        e = img[off:off+32]
        if len(e) < 32:
            break
        if e[0] == 0x00:
            break
        if e[0] == 0xE5:
            continue

        attr = e[11]
        if attr == 0x0F or (attr & 0x08):
            continue

        # basic 8.3 sanity
        raw = e[0:11]
        if any(b < 0x20 or b > 0x7E for b in raw):
            continue

        start = int.from_bytes(e[26:28], "little")
        size = int.from_bytes(e[28:32], "little")
        if 2 <= start < 720 and size < 400000:
            entries.append((off, name83(e), start, size))
    return entries

with open(IMG, "rb") as f:
    img = f.read()

sig = b"SIDEWAYSCOM"
sigpos = img.find(sig)
print("SIDEWAYSCOM at", sigpos, hex(sigpos), "LBA", sigpos // 512, "offset-in-sector", sigpos % 512)

# Try nearby 32-byte alignments around the signature.
candidates = []
for root_start in range(sigpos - 64, sigpos + 65):
    if root_start < 0:
        continue
    entries = parse_root(img, root_start)
    names = [x[1] for x in entries]
    score = sum(1 for n in names if n in [
        "SIDEWAYS.COM", "SW123.EXE", "SIDEWAYS.APP", "SWSETUP.COM",
        "SWSYMSET.EXE", "SW123VID.EXE", "SWSYMVID.EXE", "SWTXTVID.EXE",
        "SW.HLP", "WS2SW.EXE"
    ])
    if score:
        candidates.append((score, root_start, entries))

if not candidates:
    raise SystemExit("Could not locate plausible root directory")

score, root_start, entries = sorted(candidates, reverse=True)[0]
print("Using root_start", root_start, hex(root_start), "LBA", root_start // 512, "score", score)
print()

target_clusters = {}
for lba in BAD_LBAS:
    c = ((lba - DATA_LBA) // SPC) + 2
    target_clusters[lba] = c
    print("BAD LBA", lba, "maps to cluster", c, "sector-in-cluster", (lba - DATA_LBA) % SPC)
print()

for fat_off in FAT_OFFSETS:
    fat = img[fat_off:fat_off + FAT_BYTES]
    print("=== Trying FAT offset", fat_off, hex(fat_off), "===")

    hit_any = False
    for off, name, start, size in entries:
        chain = chain_for(fat, start)
        lbas = []
        for c in chain:
            lbas.extend(cluster_to_lbas(c))

        hits = [lba for lba in BAD_LBAS if lba in lbas]
        if hits:
            hit_any = True
            print(f"HIT {name:12s} start={start:4d} size={size:6d} root_off=0x{off:x} bad_lbas={hits}")

    if not hit_any:
        print("No bad-sector owner found with this FAT alignment.")
    print()

print("Directory entries found:")
for off, name, start, size in entries:
    print(f"0x{off:05x} {name:12s} start={start:4d} size={size:6d}")
