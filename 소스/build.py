"""LandNoteZip 빌드.

준비:  python -m venv <폴더> ; <폴더>\\Scripts\\python -m pip install ziglang==0.17.1
실행:  <폴더>\\Scripts\\python build.py [--out <결과 폴더>] [--work <중간 파일 폴더>] [--test]
--test 는 일부러 오류를 내는 기능이 든 시험용 실행 파일을 만든다(배포하지 않는다).
"""
import argparse, concurrent.futures as cf, hashlib, os, re, subprocess, sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
Z = HERE / "7zip"
SRC = HERE / "src"

UNITS = {
 "CPP/Common": "CRC CrcReg DynLimBuf IntToString LzFindPrepare MyMap MyString MyVector NewHandler Sha1Reg Sha256Reg "
               "StringConvert StringToInt UTFConvert Wildcard Xxh64Reg XzCrc64Init XzCrc64Reg",
 "CPP/Windows": "FileDir FileFind FileIO FileName PropVariant PropVariantConv PropVariantUtils Synchronization System TimeUtils",
 "CPP/7zip/Common": "CreateCoder CWrappers InBuffer InOutTempBuffer FilterCoder LimitedStreams LockedStream MemBlocks MethodId "
               "MethodProps OffsetStream OutBuffer OutMemStream ProgressMt ProgressUtils PropId StreamBinder StreamObjects "
               "StreamUtils UniqBlocks VirtThread",
 "CPP/7zip/Archive": "ArchiveExports ArjHandler Bz2Handler DeflateProps GzHandler LzhHandler LzmaHandler SplitHandler "
               "XzHandler ZHandler ZstdHandler",
 "CPP/7zip/Archive/Common": "CoderMixer2 DummyOutStream FindSignature InStreamWithCRC ItemNameUtils MultiStream OutStreamWithCRC "
               "HandlerOut ParseProperties",
 "CPP/7zip/Archive/7z": "7zCompressionMode 7zDecode 7zEncode 7zExtract 7zFolderInStream 7zHandler 7zHandlerOut 7zHeader 7zIn 7zOut "
               "7zProperties 7zSpecStream 7zUpdate 7zRegister",
 "CPP/7zip/Archive/Cab": "CabBlockInStream CabHandler CabHeader CabIn CabRegister",
 "CPP/7zip/Archive/Iso": "IsoHandler IsoHeader IsoIn IsoRegister",
 "CPP/7zip/Archive/Udf": "UdfHandler UdfIn",
 "CPP/7zip/Archive/Rar": "RarHandler Rar5Handler",
 "CPP/7zip/Archive/Tar": "TarHandler TarHandlerOut TarHeader TarIn TarOut TarUpdate TarRegister",
 "CPP/7zip/Archive/Zip": "ZipAddCommon ZipHandler ZipHandlerOut ZipIn ZipItem ZipOut ZipUpdate ZipRegister",
 "CPP/7zip/Compress": "Bcj2Coder Bcj2Register BcjCoder BcjRegister BitlDecoder BranchMisc BranchRegister ByteSwap BZip2Crc "
               "BZip2Decoder BZip2Encoder BZip2Register CopyCoder CopyRegister Deflate64Register DeflateDecoder DeflateEncoder "
               "DeflateRegister DeltaFilter ImplodeDecoder LzhDecoder Lzma2Decoder Lzma2Encoder Lzma2Register LzmaDecoder "
               "LzmaEncoder LzmaRegister LzOutWindow LzxDecoder PpmdDecoder PpmdEncoder PpmdRegister PpmdZip QuantumDecoder "
               "Rar1Decoder Rar2Decoder Rar3Decoder Rar3Vm Rar5Decoder RarCodecsRegister ShrinkDecoder XzDecoder XzEncoder "
               "ZDecoder ZstdDecoder",
 "CPP/7zip/Crypto": "7zAes 7zAesRegister HmacSha1 HmacSha256 MyAes MyAesReg Pbkdf2HmacSha1 RandGen Rar20Crypto Rar5Aes RarAes "
               "WzAes ZipCrypto ZipStrong",
 "C": "7zStream 7zCrc 7zCrcOpt Aes AesOpt Alloc Bcj2 Bcj2Enc Blake2s Bra Bra86 BraIA64 BwtSort CpuArch Delta HuffEnc LzFind "
      "LzFindMt LzFindOpt Lzma2Dec Lzma2DecMt Lzma2Enc LzmaDec LzmaEnc MtCoder MtDec Ppmd7 Ppmd7Dec Ppmd7aDec Ppmd7Enc Ppmd8 "
      "Ppmd8Dec Ppmd8Enc Sha1 Sha1Opt Sha256 Sha256Opt Sort SwapBytes Threads Xxh64 Xz XzCrc64 XzCrc64Opt XzDec XzEnc XzIn ZstdDec",
}
APP = "engine sys names shellreg ui main"
TARGET = ["-target", "x86_64-windows-gnu", "-mcpu=x86_64"]
COMMON = ["-O2", "-DNDEBUG", "-DZ7_ZIP_LZFSE_DISABLE", "-DUNICODE", "-D_UNICODE", "-DWINVER=0x0A00", "-D_WIN32_WINNT=0x0A00", "-DNTDDI_VERSION=0x0A000007",
          "-ffunction-sections", "-fdata-sections", "-fno-sanitize=undefined", "-Wno-everything"]


def run(cmd, env):
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", env=env)
    return r.returncode, r.stdout + r.stderr


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(HERE.parent))
    ap.add_argument("--work", default=str(HERE / ".build"))
    ap.add_argument("--test", action="store_true")
    ap.add_argument("--engine-only", action="store_true")
    a = ap.parse_args()
    work = Path(a.work); work.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, ZIG_GLOBAL_CACHE_DIR=str(work / "zig-cache"), ZIG_LOCAL_CACHE_DIR=str(work / "zig-local"))
    zig = [sys.executable, "-m", "ziglang"]
    version = re.search(r'APP_VERSION_A\s+"([^"]+)"', (SRC / "version.h").read_text("utf-8")).group(1) if (SRC / "version.h").exists() else "0"

    jobs, objs = [], []
    app_stamp = hashlib.sha1(b"".join(p.read_bytes() for p in sorted(SRC.glob("*.h")))).hexdigest()
    def add(src, flags, tag, stamp=""):
        o = work / "obj" / tag / (src.parent.name + "_" + src.stem + ".o")
        o.parent.mkdir(parents=True, exist_ok=True); objs.append(o)
        key = hashlib.sha1(src.read_bytes() + " ".join(flags).encode() + stamp.encode()).hexdigest()
        kf = o.with_suffix(".key")
        if o.exists() and kf.exists() and kf.read_text() == key: return
        jobs.append((src, o, kf, key, flags))
    for d, names in UNITS.items():
        for n in names.split():
            c = d == "C"
            add(Z / d / (n + (".c" if c else ".cpp")), COMMON + (["-std=c11"] if c else ["-std=c++17"]), "7z")
    if not a.engine_only:
        fl = [f for f in COMMON if f != "-Wno-everything"] + ["-std=c++17", "-Wall", "-Wno-macro-redefined", "-Wno-unused-parameter", "-I", str(Z / "CPP")]
        if a.test: fl.append("-DLNZ_TEST")
        for n in APP.split(): add(SRC / (n + ".cpp"), fl, "app-test" if a.test else "app", app_stamp)

    def compile_one(j):
        src, o, kf, key, flags = j
        rc, out = run(zig + ["cc" if src.suffix == ".c" else "c++", *TARGET, *flags, "-c", str(src), "-o", str(o)], env)
        if rc == 0: kf.write_text(key)
        return src, rc, out
    bad = 0
    with cf.ThreadPoolExecutor(max(2, (os.cpu_count() or 4) // 2)) as ex:
        for src, rc, out in ex.map(compile_one, jobs):
            if out.strip() and (rc or src.parent == SRC): print(f"--- {src.name}\n{out[:6000]}")
            bad += rc != 0
    print(f"컴파일 {len(jobs)}개, 실패 {bad}개")
    if bad: return 1
    if a.engine_only: return 0
    res = work / "app.res"
    rc, out = run(zig + ["rc", "/:auto-includes", "gnu", "/c", "65001", "/fo", str(res), "--", str(SRC / "app.rc")], env)
    if rc: print(out); return 1
    name = f"LandNoteZip_v{version}" + ("_test" if a.test else "") + ".exe"
    exe = work / name
    rsp = work / "link.rsp"
    rsp.write_text("\n".join('"' + str(o).replace("\\", "/") + '"' for o in objs + [res]), "utf-8")
    rc, out = run(zig + ["c++", *TARGET, "-O2", "-s", "-municode", "-Wl,--subsystem,windows", "-Wl,--gc-sections", "@" + str(rsp),
                         "-lole32", "-loleaut32", "-luuid", "-lcomctl32", "-lcomdlg32", "-lshell32", "-lshlwapi", "-ladvapi32",
                         "-luser32", "-lgdi32", "-lnormaliz", "-luxtheme", "-o", str(exe)], env)
    if rc: print(out[:8000]); return 1
    dst = Path(a.out); dst.mkdir(parents=True, exist_ok=True)
    (dst / name).write_bytes(exe.read_bytes())
    print(dst / name, f"{exe.stat().st_size:,} 바이트")
    return 0


sys.exit(main())
