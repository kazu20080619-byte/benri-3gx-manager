"""Mbed-TLS 3.6.8 を 3DS (devkitARM) 向け静的ライブラリとしてビルドし、
%USERPROFILE%\\devkitPro\\opt\\devkitpro\\portlibs\\3ds に配置する。
"""
import concurrent.futures
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
SRC = HERE / "build_tmp" / "mbedtls-3.6.8"
OBJ_DIR = HERE / "build_tmp" / "mbedtls_obj"
DKP = Path(os.environ.get("BENRI_DEVKITPRO", Path(os.environ.get("USERPROFILE", str(Path.home()))) / "devkitPro" / "opt" / "devkitpro"))
BIN = DKP / "devkitARM" / "bin"
DEST = DKP / "portlibs" / "3ds"

ARCH = ["-march=armv6k", "-mtune=mpcore", "-mfloat-abi=hard", "-mtp=soft"]
CFLAGS = ARCH + [
    "-Os", "-ffunction-sections", "-fdata-sections", "-fno-strict-aliasing",
    "-D__3DS__", "-std=c99", "-Wall", "-Wno-unused-function", "-Wno-maybe-uninitialized",
    "-I", str(DEST / "include"),
    "-I", str(SRC / "library"),
    "-I", str(DKP / "libctru" / "include"),
]

SRC_CRYPTO = [
    "aes.c", "aesni.c", "aesce.c", "aria.c", "asn1parse.c", "asn1write.c", "base64.c",
    "bignum.c", "bignum_core.c", "bignum_mod.c", "bignum_mod_raw.c", "block_cipher.c",
    "camellia.c", "ccm.c", "chacha20.c", "chachapoly.c", "cipher.c", "cipher_wrap.c",
    "constant_time.c", "cmac.c", "ctr_drbg.c", "des.c", "dhm.c", "ecdh.c", "ecdsa.c",
    "ecjpake.c", "ecp.c", "ecp_curves.c", "entropy.c", "entropy_poll.c", "error.c",
    "gcm.c", "hkdf.c", "hmac_drbg.c", "lmots.c", "lms.c", "md.c", "md5.c",
    "memory_buffer_alloc.c", "nist_kw.c", "oid.c", "padlock.c", "pem.c", "pk.c",
    "pk_ecc.c", "pk_wrap.c", "pkcs12.c", "pkcs5.c", "pkparse.c", "pkwrite.c",
    "platform.c", "platform_util.c", "poly1305.c", "psa_crypto.c", "psa_crypto_aead.c",
    "psa_crypto_cipher.c", "psa_crypto_client.c", "psa_crypto_driver_wrappers_no_static.c",
    "psa_crypto_ecp.c", "psa_crypto_ffdh.c", "psa_crypto_hash.c", "psa_crypto_mac.c",
    "psa_crypto_pake.c", "psa_crypto_rsa.c", "psa_crypto_random.c", "psa_crypto_se.c",
    "psa_crypto_slot_management.c", "psa_crypto_storage.c", "psa_its_file.c", "psa_util.c",
    "ripemd160.c", "rsa.c", "rsa_alt_helpers.c", "sha1.c", "sha256.c", "sha512.c", "sha3.c",
    "threading.c", "timing.c", "version.c", "version_features.c",
]
SRC_X509 = [
    "pkcs7.c", "x509.c", "x509_create.c", "x509_crl.c", "x509_crt.c", "x509_csr.c",
    "x509write.c", "x509write_crt.c", "x509write_csr.c",
]
SRC_TLS = [
    "debug.c", "mps_reader.c", "mps_trace.c", "net_sockets.c", "ssl_cache.c",
    "ssl_ciphersuites.c", "ssl_client.c", "ssl_cookie.c", "ssl_debug_helpers_generated.c",
    "ssl_msg.c", "ssl_ticket.c", "ssl_tls.c", "ssl_tls12_client.c", "ssl_tls12_server.c",
    "ssl_tls13_keys.c", "ssl_tls13_server.c", "ssl_tls13_client.c", "ssl_tls13_generic.c",
]

CONFIG_PATCH = """
/* === 3DS (devkitARM / libctru) overrides === */
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C
#undef MBEDTLS_HAVE_TIME_DATE
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT
#define MBEDTLS_PLATFORM_MS_TIME_ALT
#define MBEDTLS_SSL_SERVER_NAME_INDICATION
"""

PLATFORM_3DS_C = """
#include <3ds.h>
#include <string.h>
#include "mbedtls/platform_time.h"
#include "mbedtls/entropy.h"

mbedtls_ms_time_t mbedtls_ms_time(void)
{
    return (mbedtls_ms_time_t)osGetTime();
}

int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
    (void)data;
    if (!output || !olen) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    Result r = PS_GenerateRandomBytes(output, len);
    if (R_SUCCEEDED(r)) {
        *olen = len;
        return 0;
    }
    /* ps:ps が使えない環境向けフォールバック（システムティック＋時刻ミックス） */
    u64 s = svcGetSystemTick() ^ (osGetTime() * 0x9E3779B97F4A7C15ULL);
    for (size_t i = 0; i < len; ++i) {
        s ^= svcGetSystemTick();
        s ^= s >> 12;
        s ^= s << 25;
        s ^= s >> 27;
        output[i] = (unsigned char)((s * 0x2545F4914F6CDD1DULL) >> 56);
    }
    *olen = len;
    return 0;
}
"""


def run(cmd):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode != 0:
        raise RuntimeError(f"失敗: {' '.join(str(c) for c in cmd)}\n{r.stdout}{r.stderr}")


def prepare_headers():
    inc_dst = DEST / "include"
    inc_dst.mkdir(parents=True, exist_ok=True)
    for sub in ("mbedtls", "psa"):
        dst_sub = inc_dst / sub
        if dst_sub.exists():
            shutil.rmtree(dst_sub)
        shutil.copytree(SRC / "include" / sub, dst_sub)
    cfg = inc_dst / "mbedtls" / "mbedtls_config.h"
    txt = cfg.read_text(encoding="utf-8")
    if "3DS (devkitARM / libctru) overrides" not in txt:
        cfg.write_text(txt + CONFIG_PATCH, encoding="utf-8")
    lic_dst = DEST / "licenses" / "mbedtls"
    lic_dst.mkdir(parents=True, exist_ok=True)
    for lf in ("LICENSE", "apache-2.0.txt"):
        p = SRC / lf
        if p.exists():
            shutil.copyfile(p, lic_dst / lf)


def compile_one(cfile):
    src = Path(cfile) if Path(cfile).is_absolute() else (SRC / "library" / cfile)
    obj = OBJ_DIR / (src.stem + ".o")
    run([BIN / "arm-none-eabi-gcc.exe", *CFLAGS, "-c", src, "-o", obj])
    return obj


def build_lib(name, files):
    print(f"ビルド中: {name} ({len(files)} ファイル)...")
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        objs = list(ex.map(compile_one, files))
    lib_dir = DEST / "lib"
    lib_dir.mkdir(parents=True, exist_ok=True)
    out = lib_dir / name
    if out.exists():
        out.unlink()
    run([BIN / "arm-none-eabi-ar.exe", "rcs", out, *objs])
    print(f"できた: {out} ({out.stat().st_size // 1024} KB)")


def main():
    if not (SRC / "library" / "ssl_tls.c").exists():
        raise SystemExit(f"mbedtls ソースが見つかりません: {SRC}")
    OBJ_DIR.mkdir(parents=True, exist_ok=True)
    prepare_headers()
    plat_c = OBJ_DIR / "mbedtls_3ds_platform.c"
    plat_c.write_text(PLATFORM_3DS_C, encoding="utf-8")
    build_lib("libmbedcrypto.a", SRC_CRYPTO + [str(plat_c)])
    build_lib("libmbedx509.a", SRC_X509)
    build_lib("libmbedtls.a", SRC_TLS)
    print("完了: Mbed-TLS 3.6.8 (3DS) の配置が完了しました。")


if __name__ == "__main__":
    main()
