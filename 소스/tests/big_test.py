"""4GB 넘는 파일. python big_test.py <exe> <임시 폴더(15GB 필요)>"""
import subprocess, sys, time, random, hashlib, shutil, zipfile
from pathlib import Path
exe, d = sys.argv[1], Path(sys.argv[2]); sys.stdout.reconfigure(encoding="utf-8"); assert not d.exists(); d.mkdir(parents=True)
def sha(p):
    with open(p, "rb") as f: return hashlib.file_digest(f, "blake2b").hexdigest()
try:
    blob = random.randbytes(16 << 20); src = d / "큰 파일.bin"
    with open(src, "wb") as f:
        for i in range(290): f.write(i.to_bytes(4, "little") + blob[4:] if i % 2 else bytes(16 << 20))
    print("원본", f"{src.stat().st_size:,}"); h = sha(src)
    for fmt, lv in (("zip", 1), ("zip", 0), ("7z", 1)):
        a = d / f"a{lv}.{fmt}"; t = time.time()
        rc = subprocess.run([exe, "/compress", a, src, "/format", fmt, "/level", str(lv), "/quiet"], creationflags=0x08000000).returncode; t1 = time.time() - t; assert rc == 0, rc
        t = time.time(); rc = subprocess.run([exe, "/extract", a, "/to", d / "o", "/quiet"], creationflags=0x08000000).returncode; t2 = time.time() - t; assert rc == 0, rc
        assert sha(d / "o" / src.name) == h, "내용 다름"
        bz = subprocess.run([r"C:\Program Files\Bandizip\bz.exe", "t", a], capture_output=True, creationflags=0x08000000).returncode; assert bz == 0
        print(fmt, "정도", lv, f"압축 {t1:.0f}초, 풀기 {t2:.0f}초, 크기 {a.stat().st_size:,}, 반디집 검사 통과"); shutil.rmtree(d / "o"); a.unlink()
    print("4GB 시험 통과")
finally: shutil.rmtree(d)
