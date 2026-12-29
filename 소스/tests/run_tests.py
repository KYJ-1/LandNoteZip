"""LandNoteZip 자동 시험. 창을 띄우지 않는다.
python run_tests.py --exe <배포용 exe> --test-exe <시험용 exe> --work <임시 폴더> [--rar <rar 견본 폴더>] [-k 이름]
"""
import argparse, concurrent.futures as cf, ctypes, gzip, hashlib, io, lzma, bz2, os, random, shutil, stat, struct, subprocess, sys, tarfile, time, traceback, unicodedata, zipfile
from pathlib import Path

ap = argparse.ArgumentParser()
ap.add_argument("--exe", required=True); ap.add_argument("--test-exe", required=True); ap.add_argument("--work", required=True)
ap.add_argument("--rar"); ap.add_argument("-k", default="")
A = ap.parse_args()
BZ = r"C:\Program Files\Bandizip\bz.exe"
NOWIN = 0x08000000
TESTS = []


def test(f): TESTS.append(f); return f


def lp(p): return "\\\\?\\" + str(p)


class Res:
    def __init__(s, rc, text):
        s.rc, s.text, s.fails, s.notes, s.items = rc, text, {}, {}, []
        s.v = {}
        for l in text.splitlines():
            p = l.split("\t")
            if p[0] == "fail": s.fails[p[1]] = p[2]
            elif p[0] == "note": s.notes[p[1]] = p[2]
            elif p[0] in ("file", "dir"): s.items.append((p[0], p[1], int(p[2])))
            elif len(p) > 1: s.v[p[0]] = p[1]
        s.outcome = s.v.get("outcome"); s.msg = s.v.get("message", "")


def run(d, *args, exe=None, env=None, timeout=100):
    log = d / f"log{random.random()}.txt"
    e = dict(os.environ); e.update(env or {})
    r = subprocess.run([str(exe or A.exe), *map(str, args), "/quiet", "/log", str(log)], env=e, timeout=timeout, creationflags=NOWIN)
    return Res(r.returncode, log.read_text("utf-8") if log.exists() else "")


def ext(d, arc, out, *a, **k): return run(d, "/extract", arc, "/to", out, "/newfolder", "none", *a, **k)
def comp(d, out, *a, **k): return run(d, "/compress", out, *a, **k)


def bz(*a):
    r = subprocess.run([BZ, *map(str, a)], capture_output=True, creationflags=NOWIN, timeout=100)
    return r.returncode, r.stdout.decode("utf-8", "replace") + r.stderr.decode("utf-8", "replace")


def tree(root):
    out = {}
    root = lp(Path(root).resolve())
    for dp, dn, fn in os.walk(root):
        for x in dn: out[os.path.relpath(os.path.join(dp, x), root)] = None
        for x in fn:
            with open(os.path.join(dp, x), "rb") as f: out[os.path.relpath(os.path.join(dp, x), root)] = hashlib.sha1(f.read()).hexdigest()
    return out


def sample(root, big=False):
    root = Path(root)
    os.makedirs(lp(root / "1단계 폴더" / "2단계" / "3단계" / "4단계"), exist_ok=True)
    os.makedirs(lp(root / "빈 폴더" / "속도 빈 폴더"), exist_ok=True)
    (root / "용인시.json").write_text('{"이름":"용인시"}', "utf-8")
    (root / "1단계 폴더" / "2단계" / "3단계" / "4단계" / "깊은 파일.txt").write_text("깊다" * 1000, "utf-8")
    (root / "1단계 폴더" / "똠방각하 펲시콜라 힣.txt").write_text("한글", "utf-8")
    (root / "english & 'quote' (1).txt").write_text("x" * 5000)
    (root / "漢字と日本語 éü 😀.txt").write_text("u", "utf-8")
    (root / "빈파일.dat").write_bytes(b"")
    (root / "무작위.bin").write_bytes(random.randbytes(300_000))
    long = root / "긴경로"
    for i in range(6): long = long / ("아주 긴 폴더 이름입니다 " * 3 + str(i)).strip()
    os.makedirs(lp(long)); open(lp(long / "끝.txt"), "w").write("end")
    if big: (root / "큰파일.bin").write_bytes(random.randbytes(1 << 20) * 200)
    t = 1700000000
    os.utime(root / "용인시.json", (t, t))
    return root


class RawInfo(zipfile.ZipInfo):
    raw = None; flagged = False
    def _encodeFilenameFlags(self): return self.raw, (self.flag_bits | 0x800) if self.flagged else (self.flag_bits & ~0x800)


def rawzip(path, items, system=0, flagged=False):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for n, data in items:
            i = RawInfo("x"); i.raw = n; i.flagged = flagged; i.create_system = system; i.compress_type = zipfile.ZIP_DEFLATED
            if n.endswith(b"/"): i.external_attr = 0x10
            z.writestr(i, data)


def eq(a, b, m=""): assert a == b, f"{m} {a!r} != {b!r}"


# ------------------------------------------------------------------ 만들고 다시 풀기
def roundtrip(d, fmt, level):
    s = sample(d / "원본"); arc = d / f"결과.{fmt}"
    r = comp(d, arc, s, "/format", fmt, "/level", level); eq((r.rc, r.outcome), (0, "ok"), r.text)
    r = ext(d, arc, d / "out"); eq((r.rc, r.outcome), (0, "ok"), r.text)
    eq(tree(d / "out" / "원본"), tree(s)); eq(int(os.path.getmtime(d / "out" / "원본" / "용인시.json")), 1700000000)
    eq([p.name for p in d.iterdir() if "lnz~" in p.name], [])
    return s, arc


@test
def 왕복_zip_보통(d): roundtrip(d, "zip", 5)
@test
def 왕복_zip_묶기만(d): roundtrip(d, "zip", 0)
@test
def 왕복_zip_최대(d): roundtrip(d, "zip", 9)
@test
def 왕복_7z_보통(d): roundtrip(d, "7z", 5)
@test
def 왕복_7z_최대(d): roundtrip(d, "7z", 9)


@test
def 만든_zip_을_파이썬과_반디집에서(d):
    s, arc = roundtrip(d, "zip", 5)
    with zipfile.ZipFile(arc) as z:
        assert z.testzip() is None
        n = z.namelist(); assert "원본/빈 폴더/속도 빈 폴더/" in n and "원본/1단계 폴더/" in n, n
        assert all(i.flag_bits & 0x800 for i in z.infolist() if not i.filename.isascii())
        for i, e in enumerate(n):      # 상위 폴더 항목이 먼저 나오는지
            up = e.rstrip("/").rpartition("/")[0]
            if up: assert n.index(up + "/") < i
    rc, o = bz("t", arc); eq(rc, 0, o)
    rc, o = bz("x", "-y", f"-o:{d/'bz'}", arc); eq(rc, 0, o); eq(tree(d / "bz" / "원본"), tree(s))


@test
def 만든_7z_을_반디집에서(d):
    s, arc = roundtrip(d, "7z", 5)
    rc, o = bz("x", "-y", f"-o:{d/'bz'}", arc); eq(rc, 0, o); eq(tree(d / "bz" / "원본"), tree(s))


@test
def 만든_zip_을_윈도우_기본기능에서(d):
    s = d / "원본"; (s / "가 나" / "다라").mkdir(parents=True); (s / "빈 폴더").mkdir(); (s / "가 나" / "다라" / "용인시.json").write_text("한글", "utf-8"); (s / "표.txt").write_text("t")
    arc = d / "결과.zip"; eq(comp(d, arc, s).rc, 0)
    ps = f"""$ErrorActionPreference='Stop'; [Console]::OutputEncoding=[Text.Encoding]::UTF8
Expand-Archive -LiteralPath '{arc}' -DestinationPath '{d}\\ps'
New-Item -ItemType Directory '{d}\\sh' | Out-Null
$sh=New-Object -ComObject Shell.Application; $src=$sh.NameSpace('{arc}'); $sh.NameSpace('{d}\\sh').CopyHere($src.Items(), 0x614)
for($i=0;$i -lt 100;$i++){{ if((Get-ChildItem '{d}\\sh' -Recurse -File).Count -ge 2){{break}}; Start-Sleep -Milliseconds 100 }}"""
    r = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, creationflags=NOWIN); eq(r.returncode, 0, r.stderr.decode("cp949", "replace"))
    eq(tree(d / "ps" / "원본"), tree(s), "Expand-Archive"); eq(tree(d / "sh" / "원본"), tree(s), "탐색기")
    (d / "tar").mkdir(); r = subprocess.run([r"C:\Windows\System32\tar.exe", "-xf", str(arc), "-C", str(d / "tar")], capture_output=True, creationflags=NOWIN)
    eq((d / "tar" / "원본" / "표.txt").read_text(), "t", r.stderr)


# ------------------------------------------------------------------ 한글 이름
NAMES = ["자료/연락처/용인시.json", "똠방각하/펲시.txt", "한글 파일.hwp"]
def names_ok(d, arc):
    r = ext(d, arc, d / "out"); eq(r.rc, 0, r.text)
    for n in NAMES: eq((d / "out" / n).read_text("utf-8"), n)
@test
def 이름_utf8_표시있음(d):
    with zipfile.ZipFile(d / "a.zip", "w") as z:
        for n in NAMES: z.writestr(n, n)
    names_ok(d, d / "a.zip")
@test
def 이름_cp949_옛윈도우(d): rawzip(d / "a.zip", [(n.encode("cp949"), n) for n in NAMES]); names_ok(d, d / "a.zip")
@test
def 이름_cp949_유닉스표시(d): rawzip(d / "a.zip", [(n.encode("cp949"), n) for n in NAMES], 3); names_ok(d, d / "a.zip")
@test
def 이름_utf8_표시없음(d): rawzip(d / "a.zip", [(n.encode(), n) for n in NAMES], 0); names_ok(d, d / "a.zip")
@test
def 이름_맥_자모분리(d): rawzip(d / "a.zip", [(unicodedata.normalize("NFD", n).encode(), n) for n in NAMES], 3); names_ok(d, d / "a.zip")
@test
def 이름_백슬래시(d): rawzip(d / "a.zip", [(n.replace("/", "\\").encode("cp949"), n) for n in NAMES]); names_ok(d, d / "a.zip")
@test
def 이름_tar_cp949(d):
    with tarfile.open(d / "a.tar", "w", format=tarfile.GNU_FORMAT, encoding="cp949") as t:
        for n in NAMES: i = tarfile.TarInfo(n); i.size = len(n.encode()); t.addfile(i, io.BytesIO(n.encode()))
    names_ok(d, d / "a.tar")
@test
def 이름_tar_gz_cp949(d):
    with tarfile.open(d / "a.tar.gz", "w:gz", format=tarfile.GNU_FORMAT, encoding="cp949") as t:
        for n in NAMES: i = tarfile.TarInfo(n); i.size = len(n.encode()); t.addfile(i, io.BytesIO(n.encode()))
    names_ok(d, d / "a.tar.gz")
@test
def 이름_반디집이_만든_것(d):
    s = sample(d / "원본")
    for f in ("zip", "7z"):
        rc, o = bz("c", "-r", f"-fmt:{f}", d / f"b.{f}", s); eq(rc, 0, o)
        r = ext(d, d / f"b.{f}", d / f"out_{f}"); eq(r.rc, 0, r.text); eq(tree(d / f"out_{f}" / "원본"), tree(s))


# ------------------------------------------------------------------ 폴더 밖 막기, 이상한 이름
@test
def 폴더밖_막기(d):
    bad = ["../밖1.txt", "..\\밖2.txt", "a/../../밖3.txt", "/밖4.txt", "\\밖5.txt", "C:/lnz밖6.txt", "C:밖7.txt", "\\\\127.0.0.1\\c$\\밖8.txt", ".. /밖9.txt", "a/..\\..\\밖10.txt", "\\\\?\\C:\\밖11.txt"]
    rawzip(d / "a.zip", [(n.encode(), b"x") for n in bad] + [("안/정상.txt".encode(), b"ok")], flagged=True)
    r = ext(d, d / "a.zip", d / "x" / "y" / "out"); eq((r.rc, r.outcome), (1, "partial"), r.text)
    eq(len(r.fails), len(bad), r.text); eq(tree(d / "x"), {"y": None, "y\\out": None, "y\\out\\안": None, "y\\out\\안\\정상.txt": hashlib.sha1(b"ok").hexdigest()})
    eq([p for p in d.rglob("*밖*")], []); assert not os.path.exists("C:/lnz밖6.txt")
@test
def 폴더밖_tar(d):
    with tarfile.open(d / "a.tar.gz", "w:gz") as t:
        for n in ("../밖.txt", "/tmp밖.txt", "ok.txt"): i = tarfile.TarInfo(n); i.size = 1; t.addfile(i, io.BytesIO(b"x"))
        i = tarfile.TarInfo("링크"); i.type = tarfile.SYMTYPE; i.linkname = "../.."; t.addfile(i)
        i = tarfile.TarInfo("링크/뚫기.txt"); i.size = 1; t.addfile(i, io.BytesIO(b"x"))
    r = ext(d, d / "a.tar.gz", d / "out"); eq(r.rc, 1, r.text); eq(set(tree(d / "out")), {"ok.txt", "링크", "링크\\뚫기.txt"}); eq(list(d.glob("*밖*")), [])
@test
def 쓸수없는_이름(d):
    rawzip(d / "a.zip", [(n, b"x") for n in (b"con.txt", b"ab:c.txt", b"q?*.txt", b"dot.", b"sp ", b"nul", b"d./f.txt")])
    r = ext(d, d / "a.zip", d / "out"); eq(r.rc, 0, r.text)
    eq(set(tree(d / "out")), {"_con.txt", "ab_c.txt", "q__.txt", "dot_", "sp_", "_nul", "d_", "d_\\f.txt"})
@test
def 안에_같은이름_두번(d):
    rawzip(d / "a.zip", [(b"a.txt", b"1"), (b"A.TXT", b"2"), (b"a.txt", b"3")])
    r = ext(d, d / "a.zip", d / "out"); eq(r.rc, 0, r.text); eq(sorted(p.read_bytes() for p in (d / "out").iterdir()), [b"1", b"2", b"3"]); eq(len(r.notes), 2)


# ------------------------------------------------------------------ 암호
@test
def 암호(d):
    s = d / "비밀"; s.mkdir(); (s / "문서.txt").write_text("비밀 내용" * 100, "utf-8"); (s / "둘.bin").write_bytes(random.randbytes(100000))
    for f in ("zip", "7z"):
        a = d / f"a.{f}"; eq(comp(d, a, s, "/format", f, "/password", "Abc!23").rc, 0)
        r = ext(d, a, d / f"no_{f}"); eq(r.rc, 2); assert "암호가 필요" in r.msg, r.text; assert not (d / f"no_{f}").exists() or not tree(d / f"no_{f}")
        r = ext(d, a, d / f"bad_{f}", "/password", "wrong"); eq(r.rc, 2); assert "맞지 않" in r.msg, r.text
        r = ext(d, a, d / f"ok_{f}", "/password", "Abc!23"); eq(r.rc, 0, r.text); eq(tree(d / f"ok_{f}" / "비밀"), tree(s))
        rc, o = bz("x", "-y", "-p:Abc!23", f"-o:{d/('bz_'+f)}", a); eq(rc, 0, o); eq(tree(d / f"bz_{f}" / "비밀"), tree(s))
    r = run(d, "/list", d / "a.7z"); eq(r.rc, 2); assert "문서" not in r.text       # 7Z 는 이름도 가린다
    r = comp(d, d / "k.zip", s, "/password", "한글암호"); eq(r.rc, 2); assert not (d / "k.zip").exists()
    r = comp(d, d / "k.7z", s, "/format", "7z", "/password", "한글암호"); eq(r.rc, 0); eq(ext(d, d / "k.7z", d / "k", "/password", "한글암호").rc, 0)
@test
def 암호_반디집이_만든_것(d):
    s = d / "비밀"; s.mkdir(); (s / "문서.txt").write_text("비밀 내용" * 100, "utf-8")
    for f in ("zip", "7z"):
        rc, o = bz("c", "-r", f"-fmt:{f}", "-p:pw12", d / f"a.{f}", s); eq(rc, 0, o)
        eq(ext(d, d / f"a.{f}", d / f"bad_{f}", "/password", "x").rc, 2)
        r = ext(d, d / f"a.{f}", d / f"ok_{f}", "/password", "pw12"); eq(r.rc, 0, r.text); eq(tree(d / f"ok_{f}" / "비밀"), tree(s))


# ------------------------------------------------------------------ 손상
def three(p, method=zipfile.ZIP_DEFLATED):
    data = {f"f{i}.bin": random.randbytes(50000) for i in range(3)}
    with zipfile.ZipFile(p, "w", method) as z:
        for n, b in data.items(): z.writestr(n, b)
    return data
@test
def 손상_내용한곳(d):
    data = three(d / "a.zip"); b = bytearray((d / "a.zip").read_bytes()); b[75000] ^= 0xFF; (d / "a.zip").write_bytes(b)
    r = ext(d, d / "a.zip", d / "out"); eq((r.rc, r.outcome), (1, "partial"), r.text); eq(list(r.fails), ["f1.bin"]); assert "손상" in r.fails["f1.bin"]
    eq(sorted(p.name for p in (d / "out").iterdir()), ["f0.bin", "f2.bin"]); eq((d / "out" / "f2.bin").read_bytes(), data["f2.bin"])
@test
def 손상_있던파일_지키기(d):
    three(d / "a.zip"); b = bytearray((d / "a.zip").read_bytes()); b[75000] ^= 0xFF; (d / "a.zip").write_bytes(b)
    (d / "out").mkdir(); (d / "out" / "f1.bin").write_text("원래 것", "utf-8")
    r = ext(d, d / "a.zip", d / "out", "/conflict", "overwrite"); eq(r.rc, 1); eq((d / "out" / "f1.bin").read_text("utf-8"), "원래 것"); eq(len(list((d / "out").iterdir())), 3)
@test
def 손상_잘린파일(d):
    for f, mk in (("zip", lambda p: three(p)), ("7z", None), ("tar.gz", None)):
        p = d / f"a.{f}"; s = d / "s"; s.mkdir(exist_ok=True)
        if mk: mk(p)
        else:
            for i in range(3): (s / f"f{i}.bin").write_bytes(random.randbytes(50000))
            if f == "7z": eq(comp(d, p, s, "/format", "7z").rc, 0)
            else:
                with tarfile.open(p, "w:gz") as t: t.add(s, "s")
        b = p.read_bytes(); p.write_bytes(b[:len(b) * 6 // 10])
        r = ext(d, p, d / f"out_{f}"); assert r.rc in (1, 2), (f, r.text); assert r.msg or r.fails, f
        for q in (d / f"out_{f}").rglob("*.bin") if (d / f"out_{f}").exists() else []: eq(q.stat().st_size, 50000, f)     # 반쪽짜리 파일이 남지 않는다
@test
def 손상_tar_gz_검사값(d):
    with tarfile.open(d / "a.tar.gz", "w:gz") as t: i = tarfile.TarInfo("a.txt"); i.size = 5; t.addfile(i, io.BytesIO(b"hello"))
    b = bytearray((d / "a.tar.gz").read_bytes()); b[-6] ^= 1; (d / "a.tar.gz").write_bytes(b)
    r = ext(d, d / "a.tar.gz", d / "out"); eq(r.rc, 1, r.text)
@test
def 압축파일_아님(d):
    for n, b in (("a.zip", b"not a zip at all" * 100), ("b.zip", b""), ("c.7z", b"7z\xbc\xaf\x27\x1c" + bytes(100)), ("d.alz", b"ALZ\x01" + bytes(100))):
        (d / n).write_bytes(b); r = ext(d, d / n, d / "out"); eq(r.rc, 2, n); assert r.msg
    eq(ext(d, d / "없는파일.zip", d / "out").rc, 2); assert not (d / "out").exists()
@test
def 확장자가_틀려도_열기(d): three(d / "a.zip"); (d / "a.zip").rename(d / "a.dat"); eq(ext(d, d / "a.dat", d / "out").rc, 0)


# ------------------------------------------------------------------ 같은 이름, 새 폴더
@test
def 같은이름_처리(d):
    rawzip(d / "a.zip", [("가.txt".encode(), b"new"), ("나.txt".encode(), b"new")], flagged=True)
    for mode, want in (("skip", {"가.txt": b"old", "나.txt": b"new"}), ("overwrite", {"가.txt": b"new", "나.txt": b"new"}), ("rename", {"가.txt": b"old", "가 (2).txt": b"new", "나.txt": b"new"})):
        o = d / mode; o.mkdir(); (o / "가.txt").write_bytes(b"old"); os.chmod(o / "가.txt", stat.S_IREAD)
        r = ext(d, d / "a.zip", o, "/conflict", mode); eq(r.rc, 0, r.text); eq({p.name: p.read_bytes() for p in o.iterdir()}, want, mode)
        os.chmod(o / "가.txt", stat.S_IWRITE)
    o = d / "폴더충돌"; (o / "가.txt").mkdir(parents=True); r = ext(d, d / "a.zip", o, "/conflict", "overwrite"); eq(r.rc, 1); assert "폴더" in r.fails["가.txt"]
@test
def 새폴더_알아서(d):
    rawzip(d / "흩어짐.zip", [(b"a.txt", b"1"), (b"b.txt", b"2")]); rawzip(d / "묶임.zip", [(b"dir/a.txt", b"1"), (b"dir/b.txt", b"2")]); rawzip(d / "하나.zip", [(b"a.txt", b"1")])
    for n in ("흩어짐", "묶임", "하나"): eq(run(d, "/extract", d / f"{n}.zip", "/to", d / "o" / n).rc, 0)
    eq(set(tree(d / "o")), {"흩어짐", "흩어짐\\흩어짐", "흩어짐\\흩어짐\\a.txt", "흩어짐\\흩어짐\\b.txt", "묶임", "묶임\\dir", "묶임\\dir\\a.txt", "묶임\\dir\\b.txt", "하나", "하나\\a.txt"})


# ------------------------------------------------------------------ 압축할 때
@test
def 압축_조건들(d):
    s = d / "s"; s.mkdir(); (s / "a.txt").write_text("1"); (d / "x").mkdir(); (d / "x" / "s").mkdir(); (d / "x" / "s" / "b.txt").write_text("2")
    (d / "o.zip").write_text("기존", "utf-8")
    r = comp(d, d / "o.zip", s); eq(r.rc, 2); eq((d / "o.zip").read_text("utf-8"), "기존")
    r = comp(d, d / "o.zip", s, d / "x" / "s", "/conflict", "overwrite"); eq(r.rc, 0, r.text)
    eq(set(zipfile.ZipFile(d / "o.zip").namelist()), {"s/", "s/a.txt", "s (2)/", "s (2)/b.txt"})
    r = comp(d, s / "안.zip", s); eq(r.rc, 0, r.text); eq(zipfile.ZipFile(s / "안.zip").namelist(), ["s/", "s/a.txt"])     # 자기 자신은 넣지 않는다
    r = comp(d, d / "n.zip", d / "없음"); eq(r.rc, 2); assert not (d / "n.zip").exists()
@test
def 압축_사용중_파일(d):
    s = d / "s"; s.mkdir(); (s / "a.txt").write_text("1"); (s / "잠김.txt").write_text("2")
    k = ctypes.windll.kernel32; k.CreateFileW.restype = ctypes.c_void_p; k.CreateFileW.argtypes = [ctypes.c_wchar_p] + [ctypes.c_uint32] * 2 + [ctypes.c_void_p] + [ctypes.c_uint32] * 2 + [ctypes.c_void_p]
    h = k.CreateFileW(str(s / "잠김.txt"), 0x80000000, 0, None, 3, 0, None)
    try:
        for f in ("zip", "7z"):
            r = comp(d, d / f"o.{f}", s, "/format", f); eq((r.rc, r.outcome), (1, "partial"), r.text); assert "사용 중" in list(r.fails.values())[0]
            eq(set(i[1] for i in run(d, "/list", d / f"o.{f}").items), {"s", "s\\a.txt"})
    finally: k.CloseHandle(ctypes.c_void_p(h))
@test
def 압축_폴더링크(d):
    s = d / "s"; s.mkdir(); (s / "a.txt").write_text("1"); subprocess.run(["cmd", "/c", "mklink", "/J", str(s / "고리"), str(d)], capture_output=True, creationflags=NOWIN)
    r = comp(d, d / "o.zip", s); os.rmdir(s / "고리"); eq(r.rc, 1, r.text); eq(zipfile.ZipFile(d / "o.zip").namelist(), ["s/", "s/a.txt"])


# ------------------------------------------------------------------ 일시 오류, 취소 (시험용 실행 파일)
def fault(d, spec, *a, **k): return run(d, *a, exe=A.test_exe, env={"LNZ_FAULT": spec}, **k)
@test
def 일시오류_풀기(d):
    s = sample(d / "원본"); comp(d, d / "a.zip", s)
    for i, spec in enumerate(("mkdir:3:3", "create:3:2", "write:64:2", "finish:59:2", "read:64:2", "open:53:2", "create:32:1,write:59:1,mkdir:67:1")):
        r = fault(d, spec, "/extract", d / "a.zip", "/to", d / f"o{i}", "/newfolder", "none"); eq(r.rc, 0, spec + r.text); eq(tree(d / f"o{i}" / "원본"), tree(s), spec)
    r = fault(d, "move:5:2", "/extract", d / "a.zip", "/to", d / "o0", "/newfolder", "none", "/conflict", "overwrite"); eq(r.rc, 0, r.text); eq(tree(d / "o0" / "원본"), tree(s))
@test
def 일시오류_압축(d):
    s = sample(d / "원본")
    for i, spec in enumerate(("create:3:2", "write:64:2", "read:59:2", "open:64:1", "move:32:2", "finish:64:1")):
        r = fault(d, spec, "/compress", d / f"a{i}.zip", s); eq(r.rc, 0, spec + r.text); eq(ext(d, d / f"a{i}.zip", d / f"o{i}").rc, 0); eq(tree(d / f"o{i}" / "원본"), tree(s), spec)
@test
def 계속오류_이름과_이유(d):
    three(d / "a.zip")
    r = fault(d, "create:3:7", "/extract", d / "a.zip", "/to", d / "o"); eq((r.rc, r.outcome), (1, "partial"), r.text); eq(list(r.fails), ["f0.bin"]); assert "경로를 찾을 수 없습니다 (3)" in r.fails["f0.bin"], r.text
    r = fault(d, "write:5:99", "/extract", d / "a.zip", "/to", d / "p", "/newfolder", "none"); eq(r.rc, 2, r.text); eq(len(r.fails), 3); eq(tree(d / "p"), {})
@test
def 네트워크_저장확인(d):
    s = sample(d / "원본"); comp(d, d / "a.zip", s); e = {"LNZ_AS_NETWORK": "1"}
    r = run(d, "/extract", d / "a.zip", "/to", d / "o", "/newfolder", "none", exe=A.test_exe, env=e); eq(r.rc, 0, r.text); eq(tree(d / "o" / "원본"), tree(s))
    r = run(d, "/extract", d / "a.zip", "/to", d / "p", "/newfolder", "none", exe=A.test_exe, env={**e, "LNZ_FAULT": "verify:59:1"}); eq(r.rc, 1, r.text); assert "확인하지 못" in list(r.fails.values())[0]
@test
def 디스크_가득(d):
    three(d / "a.zip"); r = fault(d, "write:112:1", "/extract", d / "a.zip", "/to", d / "p", "/newfolder", "none"); eq(r.rc, 2, r.text); assert "공간" in r.msg; eq(tree(d / "p"), {}); eq(len(r.fails), 3)
    r = fault(d, "write:112:1", "/compress", d / "b.zip", d / "a.zip"); eq(r.rc, 2); assert "공간" in r.msg; eq([p.name for p in d.iterdir() if p.name.startswith("b.zip")], [])
@test
def 도중_취소(d):
    s = d / "s"; s.mkdir(); blob = random.randbytes(1 << 20)
    for i in range(4):
        with open(s / f"{i}.bin", "wb") as f:
            for _ in range(150): f.write(blob)
    r = run(d, "/compress", d / "c.7z", s, "/format", "7z", exe=A.test_exe, env={"LNZ_CANCEL_MS": "300"}); eq((r.rc, r.outcome), (3, "canceled"), r.text); eq([p.name for p in d.iterdir() if p.name.startswith("c.7z")], [])
    eq(comp(d, d / "a.zip", s, "/level", 0).rc, 0)
    r = run(d, "/extract", d / "a.zip", "/to", d / "o", "/newfolder", "none", exe=A.test_exe, env={"LNZ_CANCEL_MS": "150"}); eq((r.rc, r.outcome), (3, "canceled"), r.text)
    for p in (d / "o").rglob("*.bin"): eq(p.stat().st_size, 150 << 20)          # 쓰다 만 파일은 지운다
@test
def 탐색기_등록_해제(d):
    r = run(d, "/regtest", d / "hive.dat", exe=A.test_exe); t = r.text
    assert t.startswith("00 11 2 00 00 "), t; assert "남음" not in t, t; assert "Other.App" in t, t; assert "LandNoteZip" not in t, t


# ------------------------------------------------------------------ 다른 형식 풀기
@test
def 형식_tar_종류(d):
    s = d / "s"; (s / "하위").mkdir(parents=True); (s / "하위" / "한글.txt").write_text("내용", "utf-8"); (s / "빈").mkdir()
    for e, m in (("tar", "w"), ("tar.gz", "w:gz"), ("tgz", "w:gz"), ("tar.bz2", "w:bz2"), ("tar.xz", "w:xz"), ("txz", "w:xz")):
        with tarfile.open(d / f"a.{e}", m) as t: t.add(s, "s")
        r = ext(d, d / f"a.{e}", d / f"o_{e}"); eq(r.rc, 0, e + r.text); eq(tree(d / f"o_{e}" / "s"), tree(s), e)
    import zstandard
    (d / "a.tar.zst").write_bytes(zstandard.compress((d / "a.tar").read_bytes())); eq(ext(d, d / "a.tar.zst", d / "z").rc, 0); eq(tree(d / "z" / "s"), tree(s))
@test
def 형식_한개짜리(d):
    b = "한글 내용".encode() * 1000
    (d / "보고서.txt.gz").write_bytes(gzip.compress(b)); (d / "보고서.txt.xz").write_bytes(lzma.compress(b)); (d / "보고서.txt.bz2").write_bytes(bz2.compress(b)); (d / "보고서.txt.lzma").write_bytes(lzma.compress(b, lzma.FORMAT_ALONE))
    for e in ("gz", "xz", "bz2", "lzma"): r = ext(d, d / f"보고서.txt.{e}", d / e); eq(r.rc, 0, r.text); eq((d / e / "보고서.txt").read_bytes(), b, e)
@test
def 형식_cab_iso_lzh_분할(d):
    s = d / "s"; (s / "sub").mkdir(parents=True); (s / "a.txt").write_text("aaa"); (s / "sub" / "한글.bin").write_bytes(random.randbytes(300000))
    r = subprocess.run(["makecab", str(s / "a.txt"), str(d / "a.cab")], capture_output=True, creationflags=NOWIN); eq(r.returncode, 0); eq(ext(d, d / "a.cab", d / "cab").rc, 0); eq((d / "cab" / "a.txt").read_text(), "aaa")
    for f in ("iso", "lzh"):
        rc, o = bz("c", "-r", f"-fmt:{f}", d / f"a.{f}", s); eq(rc, 0, o); r = ext(d, d / f"a.{f}", d / f); eq(r.rc, 0, r.text); eq({k.lower(): v for k, v in tree(d / f / "s").items()}, {k.lower(): v for k, v in tree(s).items()}, f)
    whole = d / "w.7z"; eq(comp(d, whole, s, "/format", "7z").rc, 0); b = whole.read_bytes(); n = len(b) // 3 + 1
    for i in range(3): (d / f"part.7z.00{i+1}").write_bytes(b[i * n:(i + 1) * n])
    r = ext(d, d / "part.7z.002", d / "sp"); eq(r.rc, 0, r.text); eq(tree(d / "sp" / "s"), tree(s))
    (d / "part.7z.003").unlink(); eq(ext(d, d / "part.7z.001", d / "sp2").rc, 2)
    rc, o = bz("c", "-r", "-fmt:zip", "-v:100000", d / "v.zip", s); eq(rc, 0, o); r = ext(d, d / "v.zip", d / "vz") if (d / "v.zip").exists() else ext(d, d / "v.zip.001", d / "vz"); eq(r.rc, 0, r.text); eq(tree(d / "vz" / "s"), tree(s))
@test
def 인터넷_표시_이어가기(d):
    rawzip(d / "a.zip", [(b"a.txt", b"1"), (b"b/c.txt", b"2")])
    ext(d, d / "a.zip", d / "o1"); assert not os.path.exists(str(d / "o1" / "a.txt") + ":Zone.Identifier")
    open(str(d / "a.zip") + ":Zone.Identifier", "w").write("[ZoneTransfer]\r\nZoneId=3\r\n")
    r = ext(d, d / "a.zip", d / "o2"); eq(r.rc, 0); assert "ZoneId=3" in open(str(d / "o2" / "b" / "c.txt") + ":Zone.Identifier").read(); eq((d / "o2" / "a.txt").read_bytes(), b"1")
@test
def 형식_zip_z01(d):
    # 표준 나눠진 ZIP: a.z01 + a.zip (자리 번호를 직접 고쳐 만든다)
    data = random.randbytes(90000); rawzip(d / "w.zip", [(b"a.bin", data)]); b = bytearray((d / "w.zip").read_bytes()); cut = 50000
    first = b"PK\x07\x08" + bytes(b[:cut]); rest = bytearray(b[cut:]); cd = rest.rfind(b"PK\x01\x02"); end = rest.rfind(b"PK\x05\x06")
    struct.pack_into("<H", rest, cd + 34, 0); struct.pack_into("<I", rest, cd + 42, 4)
    struct.pack_into("<HH", rest, end + 4, 1, 1); struct.pack_into("<I", rest, end + 16, cd)
    (d / "a.z01").write_bytes(first); (d / "a.zip").write_bytes(rest)
    r = ext(d, d / "a.z01", d / "o"); eq(r.rc, 0, r.text); eq((d / "o" / "a.bin").read_bytes(), data)
    (d / "a.z01").unlink(); r = ext(d, d / "a.zip", d / "o2"); assert r.rc in (1, 2), r.text; assert r.msg or r.fails
@test
def 형식_rar(d):
    if not A.rar: print("  (rar 견본 없음: 건너뜀)"); return
    import rarfile
    n = 0
    for p in sorted(Path(A.rar).glob("*.rar")):
        x = p.name; o = d / p.stem
        if x.startswith("rar15") or "part2" in x or "part3" in x: continue
        r = ext(d, p, o, "/password", "password"); n += 1
        try: want = {i.filename: i for i in rarfile.RarFile(p).infolist()}
        except Exception: want = None
        print(f"  {x}: {r.outcome} {r.msg} {list(r.fails.items())[:2]}")
        assert r.outcome in ("ok", "partial", "failed")
        if r.outcome == "ok" and want and x != "unicode.rar":      # 유니코드 이름이 없는 옛 유닉스 RAR3 은 이름이 깨진다(알려진 한계)
            for k, i in want.items():
                if i.is_file(): eq((o / k).stat().st_size, i.file_size, x)
    assert n > 5


def wipe(d):
    def fix(fn, p, e):
        os.chmod(p, stat.S_IWRITE); fn(p)
    if d.exists(): shutil.rmtree(lp(d), onexc=fix)


def one(f):
    d = Path(A.work) / f.__name__; wipe(d); d.mkdir(parents=True); t = time.time()
    try: f(d); ok, m = True, ""
    except Exception as e: ok, m = False, "".join(traceback.format_exception(e)[-3:])[-3000:]
    if ok: wipe(d)
    return f.__name__, ok, time.time() - t, m


random.seed(7)
sel = [t for t in TESTS if A.k in t.__name__]
sys.stdout.reconfigure(encoding="utf-8")
bad = 0
with cf.ThreadPoolExecutor(6) as ex:
    for n, ok, s, m in ex.map(one, sel):
        bad += not ok; print(("통과" if ok else "실패"), f"{s:5.1f}s", n); m and print(m)
print(f"\n{len(sel)}개 중 {len(sel) - bad}개 통과")
sys.exit(bool(bad))
