"""Builds American English text for the PAL game from the user's own NTSC-U disc image.

    python tools/make_us_text.py [usa.rvz] [pal DATA dir]

Reads US/Message/message.carc from the RVZ (RZTE01, read only) and EN/Message/message.carc from the extracted PAL
disc, and writes <DATA>/text_us/EN/Message/message.carc. The disc files are not changed. The game uses it unless
Config.toml has [game] us_text = false. Both files hold the same 3398 message ids. Unit labels are American (ft., yd., mph);
the runtime switches the golf games to those units. PAL wording or codes are kept where the PAL game needs them (see
merge()). Needs a zstd DLL (ZSTD_DLL, or the one that comes with Git for Windows).
"""
import ctypes, ctypes.util, os, re, shutil, struct, sys


def load_zstd():
    names = [os.environ.get("ZSTD_DLL"), ctypes.util.find_library("libzstd"), ctypes.util.find_library("zstd")]
    git = shutil.which("git")
    if git:
        root = os.path.dirname(os.path.dirname(os.path.realpath(git)))
        names += [os.path.join(root, "mingw64", "bin", "libzstd.dll"), os.path.join(root, "bin", "libzstd.dll"),
                  os.path.join(os.path.dirname(root), "mingw64", "bin", "libzstd.dll")]
    for n in names:
        if n and os.path.exists(n):
            z = ctypes.CDLL(n)
            z.ZSTD_decompress.restype = ctypes.c_size_t
            z.ZSTD_decompress.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_size_t]
            z.ZSTD_isError.argtypes = [ctypes.c_size_t]
            return z
    sys.exit("no zstd DLL found: set ZSTD_DLL")


class Rvz:
    """Just enough of Dolphin's RVZ (zstd) to read files of a Wii partition; its data is stored decrypted."""
    def __init__(self, path):
        self.z = load_zstd()
        self.f = open(path, "rb")
        self.f.seek(0x48)
        h = self.f.read(0xDC)
        _, comp, _, self.chunk = struct.unpack(">IIiI", h[:16])
        if comp != 5:
            sys.exit("only zstd RVZ images are supported")
        np, ps, po = struct.unpack(">IIQ", h[0x90:0xA0])
        _, _, _, ng, go, gs = struct.unpack(">IQIIQI", h[0xB4:0xD4])
        self.f.seek(go)
        self.groups = self.unzstd(self.f.read(gs), ng * 12)
        self.f.seek(po)
        d = self.f.read(np * ps)
        self.parts = [[struct.unpack_from(">IIII", d, k * ps + 16 + 16 * j) for j in (0, 1)] for k in range(np)]
        self.per = self.chunk // 0x8000 * 0x7C00
        self.cache = {}

    def unzstd(self, d, cap):
        b = ctypes.create_string_buffer(cap)
        n = self.z.ZSTD_decompress(b, cap, d, len(d))
        if self.z.ZSTD_isError(n):
            sys.exit("zstd error: damaged image?")
        return b.raw[:n]

    def group(self, g):
        if g not in self.cache:
            off, size, packed = struct.unpack_from(">III", self.groups, g * 12)
            comp, size = size >> 31, size & 0x7FFFFFFF
            if size == 0:
                r = bytes(self.per)
            else:
                self.f.seek(off * 4)
                d = self.f.read(size)
                if comp:
                    d = self.unzstd(d, self.per + 0x20000)
                skip = 2 + 22 * struct.unpack(">H", d[:2])[0]  # hash exceptions
                r = d[skip if comp else (skip + 3) & ~3:]
                if packed:
                    src, r, i = r, bytearray(), 0
                    while i < packed and i < len(src):
                        n = struct.unpack_from(">I", src, i)[0]
                        i += 4
                        if n >> 31:  # generated padding between files: contents not needed
                            r += bytes(n & 0x7FFFFFFF)
                            i += 68
                        else:
                            r += src[i:i + n]
                            i += n
                    r = bytes(r)
            self.cache[g] = r
        return self.cache[g]

    def read(self, part, off, n):
        out, p = b"", self.parts[part]
        while n > 0:
            sec = off // 0x7C00 + p[0][0]
            fs, _, fg, _ = next(e for e in p if e[0] <= sec < e[0] + e[1])
            rel = off - (fs - p[0][0]) * 0x7C00
            t = self.group(fg + rel // self.per)[rel % self.per:][:n]
            out, off, n = out + t, off + len(t), n - len(t)
        return out

    def file(self, disc_id, path):
        for k in range(len(self.parts)):
            if self.read(k, 0, 6) != disc_id:
                continue
            fo, fz = (x * 4 for x in struct.unpack(">II", self.read(k, 0x424, 8)))
            fst = self.read(k, fo, fz)
            n = struct.unpack_from(">I", fst, 8)[0]
            stack = [("", n)]
            for i in range(1, n):
                while i >= stack[-1][1]:
                    stack.pop()
                a, o, z = struct.unpack_from(">III", fst, 12 * i)
                s = 12 * n + (a & 0xFFFFFF)
                name = stack[-1][0] + "/" + fst[s:fst.index(b"\0", s)].decode()
                if a >> 24:
                    stack.append((name, z))
                elif name == path:
                    return self.read(k, o * 4, z)
        sys.exit(f"{path} not found: not a {disc_id.decode()} image?")


def yaz0_unpack(d):
    n, o, i = struct.unpack_from(">I", d, 4)[0], bytearray(), 16
    while len(o) < n:
        c = d[i]
        i += 1
        for b in range(8):
            if len(o) >= n:
                break
            if c & (0x80 >> b):
                o.append(d[i])
                i += 1
            else:
                dist, l = ((d[i] & 15) << 8 | d[i + 1]) + 1, d[i] >> 4
                i += 2
                if l == 0:
                    l = d[i] + 0x12
                    i += 1
                else:
                    l += 2
                for _ in range(l):
                    o.append(o[-dist])
    return bytes(o)


def yaz0_pack(d):
    out, seen, i = bytearray(b"Yaz0" + struct.pack(">III", len(d), 0, 0)), {}, 0
    def note(k):
        if k + 3 <= len(d):
            seen.setdefault(d[k:k + 3], []).append(k)
    while i < len(d):
        at, code = len(out), 0
        out.append(0)
        for b in range(8):
            if i >= len(d):
                break
            best, where = 0, 0
            for c in reversed(seen.get(d[i:i + 3], [])[-48:]):
                if i - c > 0x1000:
                    break
                l = 3
                while l < 0x111 and i + l < len(d) and d[c + l] == d[i + l]:
                    l += 1
                if l > best:
                    best, where = l, c
            if best >= 3:
                dist = i - where - 1
                if best >= 0x12:
                    out += bytes((dist >> 8, dist & 255, best - 0x12))
                else:
                    out += bytes((best - 2 << 4 | dist >> 8, dist & 255))
            else:
                code |= 0x80 >> b
                out.append(d[i])
                best = 1
            for k in range(i, i + best):
                note(k)
            i += best
        out[at] = code
    return bytes(out)


class Bmg:
    def __init__(self, carc):
        self.arc = yaz0_unpack(carc)
        root = struct.unpack_from(">I", self.arc, 4)[0]
        if struct.unpack_from(">I", self.arc, root + 8)[0] != 2:
            sys.exit("message.carc: expected one file")
        self.entry = root + 12
        self.start, size = struct.unpack_from(">II", self.arc, self.entry + 4)
        self.b = self.arc[self.start:self.start + size]
        self.sec, p = {}, 0x20
        while p + 8 <= len(self.b) and self.b[p:p + 4] in (b"INF1", b"DAT1", b"MID1"):
            n = struct.unpack_from(">I", self.b, p + 4)[0]
            self.sec[self.b[p:p + 4]] = self.b[p + 8:p + n]
            p += n
        inf, dat, mid = self.sec[b"INF1"], self.sec[b"DAT1"], self.sec[b"MID1"]
        self.count, self.size = struct.unpack_from(">HH", inf)
        self.ids = struct.unpack_from(f">{self.count}I", mid, 8)
        self.attr = [inf[12 + k * self.size:8 + (k + 1) * self.size] for k in range(self.count)]
        self.text = {}
        for k, i in enumerate(self.ids):
            o = e = struct.unpack_from(">I", inf, 8 + k * self.size)[0]
            while dat[e:e + 2] != b"\0\0":
                e += dat[e + 2] if dat[e:e + 2] == b"\0\x1a" else 2
            self.text[i] = dat[o:e]

    def rebuild(self, text):
        dat, where = bytearray(b"\0\0"), {b"": 0}
        inf = bytearray(self.sec[b"INF1"][:8])
        for i, a in zip(self.ids, self.attr):
            t = text[i]
            if t not in where:
                where[t] = len(dat)
                dat += t + b"\0\0"
            inf += struct.pack(">I", where[t]) + a
        body = b""
        for tag, d in ((b"INF1", bytes(inf)), (b"DAT1", bytes(dat)), (b"MID1", self.sec[b"MID1"])):
            d += bytes(-(len(d) + 8) % 32)
            body += tag + struct.pack(">I", len(d) + 8) + d
        b = bytearray(self.b[:0x20] + body)
        struct.pack_into(">I", b, 8, len(b))
        arc = bytearray(self.arc[:self.start] + b)
        struct.pack_into(">I", arc, self.entry + 8, len(b))
        return yaz0_pack(bytes(arc))


# Hints that describe a Wii Remote motion the VR game replaced with the real one (\ue043 = the B button picture).
VR_TEXT = {
    0xb15832: "Reach out to the rack and\npress \ue043 to grab a ball.",
    0xb15833: "Throw the ball at the\nhoop and let go of\n\ue043 to shoot.",
    0xb15834: "Throw it up in a high arc,\njust like a real ball.\nNice and easy!",
    0xb15835: "Press \ue043 to take a ball,\nthen throw it and\nlet go to shoot!",
}


def codes(t):
    """The control codes of a message (0x1A, length, data) without colour (FF) and pause (05) codes."""
    out, i = [], 0
    while i < len(t):
        if t[i:i + 2] == b"\0\x1a":
            if t[i + 3] not in (0xFF, 0x05):
                out.append(t[i:i + t[i + 2]])
            i += t[i + 2]
        else:
            i += 2
    return out


def merge(pal, us):
    u16 = lambda s: s.encode("utf-16-be")
    known = {c for t in pal.text.values() for c in re.sub(r"\x1a.*", "", t.decode("utf-16-be", "replace"))}
    out, kept, fixed = {}, [], []
    for i in pal.ids:
        p, t = pal.text[i], us.text[i]
        a, b = codes(p), codes(t)
        # Unit labels (ft., yd., mph) are taken over too: the runtime turns on the game's American conversions
        # in both golf games, and elsewhere the American game shows the same numbers under its own labels.
        if len(b) == len(a) + 1 and t.startswith(b[0] + u16(" ")) and sorted(b[1:]) == sorted(a):
            t = t[len(b[0]) + 2:]  # US hints start with a number the PAL game does not give
        elif sorted(a) != sorted(b):
            if len(a) == len(b) == 1:
                t = t.replace(b[0], a[0])  # another slot for the same name
            else:
                t = p
        if u16("#") in t and "#" not in known:
            t = t.replace(u16("#"), u16("No. "))  # no PAL text uses it, so the font may not have it
        if i in VR_TEXT:
            t = u16(VR_TEXT[i])
        if t == p and us.text[i] != p:
            kept.append(i)
        elif t != us.text[i]:
            fixed.append(i)
        if sorted(codes(t)) != sorted(a):
            sys.exit(f"message {i:#x}: codes do not match")
        out[i] = t
    return out, kept, fixed


def main():
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    rvz = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "disc", "wii_sports_resort_usa.rvz")
    data = sys.argv[2] if len(sys.argv) > 2 else os.path.join(here, "build", "extracted")
    with open(os.path.join(data, "files", "EN", "Message", "message.carc"), "rb") as f:
        pal_raw = f.read()
    pal, us = Bmg(pal_raw), Bmg(Rvz(rvz).file(b"RZTE01", "/US/Message/message.carc"))
    if pal.ids != us.ids or pal.attr != us.attr:
        sys.exit("the two versions do not hold the same messages")
    text, kept, fixed = merge(pal, us)
    packed = pal.rebuild(text)
    if Bmg(packed).text != text:
        sys.exit("self-check failed")
    if Bmg(pal.rebuild(pal.text)).text != pal.text:
        sys.exit("self-check failed (PAL)")
    out = os.path.join(data, "text_us", "EN", "Message", "message.carc")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "wb") as f:
        f.write(packed)
    changed = sum(text[i] != pal.text[i] for i in pal.ids)
    print(f"{len(text)} messages, {changed} in American wording, {len(kept)} kept PAL, {len(fixed)} adjusted")
    print(f"size {len(packed)} (PAL {len(pal_raw)}), unpacked {len(Bmg(packed).arc)} (PAL {len(pal.arc)})")
    for name, l in (("kept PAL", kept), ("adjusted", fixed)):
        for i in l:
            print(f"  {name} {i:#x}: {ascii(text[i].decode('utf-16-be', 'replace'))[:120]}")


if __name__ == "__main__":
    main()
