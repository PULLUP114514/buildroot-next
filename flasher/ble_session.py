#!/usr/bin/env python3
"""ePass Next BLE Pairing & Session Encryption Protocol v1."""

from __future__ import annotations

import asyncio
import base64
import ctypes
import ctypes.util
from datetime import datetime, timezone
import hashlib
import hmac
import json
import os
from pathlib import Path
import secrets
import socket
import struct
import time
from typing import Any, Callable, Optional
from urllib.parse import parse_qs, urlsplit

UUID_TEMPLATE = "6e4000{:02x}-b5a3-f393-e0a9-e50e24dcca9e"
SERVICE_UUID = UUID_TEMPLATE.format(0x01)
UART_RX_UUID = UUID_TEMPLATE.format(0x02)
UART_TX_UUID = UUID_TEMPLATE.format(0x03)
CONTROL_UUID = UUID_TEMPLATE.format(0x04)
LOG_UUID = UUID_TEMPLATE.format(0x05)
OTA_UPLOAD_UUID = UUID_TEMPLATE.format(0x06)
OTA_STATUS_UUID = UUID_TEMPLATE.format(0x07)
FILE_REQUEST_UUID = UUID_TEMPLATE.format(0x08)
FILE_REPLY_UUID = UUID_TEMPLATE.format(0x09)
AUTH_UUID = UUID_TEMPLATE.format(0x0A)

ADV_COMPANY_ID = 0xE9A5
ADV_FLAG_PAIRABLE = 0x01
ADV_FLAG_RESCUE = 0x02
ADV_FLAG_APP_READY = 0x04
ADV_FLAG_HAS_ALIAS = 0x08

OP_HELLO = 0x01
OP_RESUME_INIT = 0x10
OP_RESUME_ACK = 0x11
OP_RESUME_FIN = 0x12
OP_AUTH_OK = 0x13
OP_PAIR_INIT = 0x20
OP_PAIR_COMMIT = 0x21
OP_PAIR_NONCE = 0x22
OP_PAIR_REVEAL = 0x23
OP_PAIR_CONFIRM = 0x24
OP_PAIR_STATUS = 0x25
OP_ERROR = 0x7F

PAIR_MODE_QR = 0x01
PAIR_MODE_NC = 0x02
PAIR_MODE_RESCUE = 0x03

ERR_PAIRING_CLOSED = 0x01
ERR_RESCUE_INACTIVE = 0x02
ERR_AUTH_FAILED = 0x03
ERR_UNKNOWN_BOND = 0x04
ERR_USER_REJECTED = 0x05
ERR_TIMEOUT = 0x06
ERR_RATE_LIMITED = 0x07
ERR_BAD_PACKET = 0x08

ERROR_NAMES = {
    ERR_PAIRING_CLOSED: "pairing_closed",
    ERR_RESCUE_INACTIVE: "rescue_inactive",
    ERR_AUTH_FAILED: "auth_failed",
    ERR_UNKNOWN_BOND: "unknown_bond",
    ERR_USER_REJECTED: "user_rejected",
    ERR_TIMEOUT: "timeout",
    ERR_RATE_LIMITED: "rate_limited",
    ERR_BAD_PACKET: "bad_packet",
}

AEAD_OVERHEAD = 20
MAX_PLAINTEXT = 224
MIN_MTU = 128

_UUID_TO_CHR_ID = {UUID_TEMPLATE.format(i): i for i in range(2, 10)}


class BleSecurityError(RuntimeError):
    def __init__(self, message: str, code: Optional[int] = None):
        super().__init__(message)
        self.code = code


class UnknownBondError(BleSecurityError):
    def __init__(self, device_id: str, message: Optional[str] = None):
        super().__init__(message or f"设备 {device_id} 未配对或绑定已失效，请先运行 epntool pair", ERR_UNKNOWN_BOND)
        self.device_id = device_id


def chr_id_for_uuid(char_uuid: Any) -> Optional[int]:
    if not isinstance(char_uuid, str):
        uuid_attr = getattr(char_uuid, "uuid", None)
        if not isinstance(uuid_attr, str):
            return None
        char_uuid = uuid_attr
    return _UUID_TO_CHR_ID.get(char_uuid.lower())


def sha256(data: bytes) -> bytes:
    return hashlib.sha256(data).digest()


def hmac_sha256(key: bytes, data: bytes) -> bytes:
    return hmac.new(key, data, hashlib.sha256).digest()


def hkdf_sha256(salt: bytes, ikm: bytes, info: bytes, length: int) -> bytes:
    if not salt:
        salt = b"\x00" * 32
    prk = hmac_sha256(salt, ikm)
    okm = bytearray()
    prev = b""
    counter = 1
    while len(okm) < length:
        prev = hmac_sha256(prk, prev + info + bytes([counter]))
        okm.extend(prev)
        counter += 1
    return bytes(okm[:length])


def parse_manufacturer_data(mfg_data: Optional[dict]) -> Optional[dict]:
    if not isinstance(mfg_data, dict):
        return None
    raw = mfg_data.get(ADV_COMPANY_ID)
    if not isinstance(raw, (bytes, bytearray, memoryview)) or len(raw) < 4:
        return None
    raw = bytes(raw)
    if raw[0] != 1:
        return None
    flags = raw[1]
    id_tail = raw[2:4].hex()
    return {
        "ver": raw[0],
        "flags": flags,
        "id_tail": id_tail,
        "pairable": bool(flags & ADV_FLAG_PAIRABLE),
        "rescue": bool(flags & ADV_FLAG_RESCUE),
        "app_ready": bool(flags & ADV_FLAG_APP_READY),
        "has_alias": bool(flags & ADV_FLAG_HAS_ALIAS),
    }


def is_epass_advert(device: Any, advert: Any) -> bool:
    uuids = getattr(advert, "service_uuids", None) or []
    if any(str(u).lower() == SERVICE_UUID for u in uuids):
        return True
    if parse_manufacturer_data(getattr(advert, "manufacturer_data", None)) is not None:
        return True
    name = getattr(advert, "local_name", None) or getattr(device, "name", None) or ""
    return name.startswith("EPASS-")


def parse_ble_pair_qr(url: str) -> dict:
    parsed = urlsplit(url.strip())
    if parsed.scheme != "https" or parsed.netloc != "epnext.iccmc.cc" or parsed.path != "/pair":
        raise ValueError("无效的配对二维码链接（期望 https://epnext.iccmc.cc/pair#...）")
    params = parse_qs(parsed.fragment, keep_blank_values=True, strict_parsing=False)
    for key, vals in params.items():
        if len(vals) != 1:
            raise ValueError(f"配对链接参数重复：{key}")
    flat = {k: v[0] for k, v in params.items()}
    if flat.get("v") != "1" or flat.get("mode") != "ble":
        raise ValueError("配对链接不是 BLE 配对码（要求 v=1&mode=ble）")
    if "url" in flat or "psk" in flat:
        raise ValueError("BLE 配对码不能包含 url/psk")
    dev_id = flat.get("id", "").lower()
    if len(dev_id) != 12 or any(c not in "0123456789abcdef" for c in dev_id):
        raise ValueError("配对链接 device_id 无效")
    ticket_b64 = flat.get("ticket", "")
    if len(ticket_b64) != 22:
        raise ValueError("配对链接 ticket 长度无效")
    try:
        padded = ticket_b64 + "=" * (-len(ticket_b64) % 4)
        ticket = base64.urlsafe_b64decode(padded.encode("ascii"))
    except Exception as exc:
        raise ValueError("配对链接 ticket 编码无效") from exc
    if len(ticket) != 16:
        raise ValueError("配对链接 ticket 必须解码为 16 字节")
    return {"v": 1, "mode": "ble", "id": dev_id, "ticket": ticket, "ticket_b64": ticket_b64}


def sanitize_client_name(name: Optional[str] = None) -> bytes:
    raw = (name or "").strip()
    if not raw:
        host = socket.gethostname().split(".")[0] or "host"
        raw = f"epntool@{host}"
    cleaned = "".join(ch for ch in raw if ord(ch) >= 0x20 and ord(ch) != 0x7F)
    if not cleaned:
        cleaned = "epntool"
    data = cleaned.encode("utf-8")
    if len(data) > 24:
        cut = 24
        while cut > 0 and (data[cut] & 0xC0) == 0x80:
            cut -= 1
        data = data[:cut] or b"epntool"
    return data


# ---- Crypto backends (cryptography primary, ctypes OpenSSL 3 fallback) ----

class _CryptographyBackend:
    name = "cryptography"

    def __init__(self) -> None:
        from cryptography.hazmat.primitives.asymmetric import ec
        from cryptography.hazmat.primitives.ciphers.aead import AESGCM
        from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat
        self._ec = ec
        self._AESGCM = AESGCM
        self._Encoding = Encoding
        self._PublicFormat = PublicFormat

    def p256_keygen(self) -> tuple[Any, bytes]:
        priv = self._ec.generate_private_key(self._ec.SECP256R1())
        pub = priv.public_key().public_bytes(
            self._Encoding.X962, self._PublicFormat.UncompressedPoint
        )
        return priv, pub

    def p256_ecdh(self, priv: Any, peer_pub65: bytes) -> bytes:
        if len(peer_pub65) != 65 or peer_pub65[0] != 0x04:
            raise ValueError("invalid P-256 public key")
        peer = self._ec.EllipticCurvePublicKey.from_encoded_point(self._ec.SECP256R1(), peer_pub65)
        return priv.exchange(self._ec.ECDH(), peer)

    def aes128_gcm_seal(self, key16: bytes, nonce12: bytes, aad: bytes, plain: bytes) -> bytes:
        return self._AESGCM(key16).encrypt(nonce12, plain, aad)

    def aes128_gcm_open(self, key16: bytes, nonce12: bytes, aad: bytes, ct_and_tag: bytes) -> bytes:
        return self._AESGCM(key16).decrypt(nonce12, ct_and_tag, aad)


class _CtypesOpenSSLBackend:
    """OpenSSL 3 libcrypto.so.3 fallback when python cryptography is not installed."""

    name = "openssl-ctypes"
    _EVP_PKEY_PUBLIC_KEY = 0x86
    _EVP_CTRL_AEAD_SET_IVLEN = 0x9
    _EVP_CTRL_AEAD_GET_TAG = 0x10
    _EVP_CTRL_AEAD_SET_TAG = 0x11

    def __init__(self) -> None:
        lib_path = ctypes.util.find_library("crypto") or "libcrypto.so.3"
        try:
            lib = ctypes.CDLL(lib_path)
        except OSError:
            lib = ctypes.CDLL("libcrypto.so.3")
        self._lib = lib

        vp = ctypes.c_void_p
        ci = ctypes.c_int
        cs = ctypes.c_size_t
        cp = ctypes.c_char_p

        lib.EVP_PKEY_Q_keygen.argtypes = [vp, cp, cp, cp]
        lib.EVP_PKEY_Q_keygen.restype = vp
        lib.EVP_PKEY_free.argtypes = [vp]
        lib.EVP_PKEY_free.restype = None
        lib.EVP_PKEY_get_octet_string_param.argtypes = [vp, cp, ctypes.c_void_p, cs, ctypes.POINTER(cs)]
        lib.EVP_PKEY_get_octet_string_param.restype = ci

        lib.OSSL_PARAM_BLD_new.argtypes = []
        lib.OSSL_PARAM_BLD_new.restype = vp
        lib.OSSL_PARAM_BLD_free.argtypes = [vp]
        lib.OSSL_PARAM_BLD_free.restype = None
        lib.OSSL_PARAM_BLD_push_utf8_string.argtypes = [vp, cp, cp, cs]
        lib.OSSL_PARAM_BLD_push_utf8_string.restype = ci
        lib.OSSL_PARAM_BLD_push_octet_string.argtypes = [vp, cp, vp, cs]
        lib.OSSL_PARAM_BLD_push_octet_string.restype = ci
        lib.OSSL_PARAM_BLD_to_param.argtypes = [vp]
        lib.OSSL_PARAM_BLD_to_param.restype = vp
        lib.OSSL_PARAM_free.argtypes = [vp]
        lib.OSSL_PARAM_free.restype = None

        lib.EVP_PKEY_CTX_new_from_name.argtypes = [vp, cp, cp]
        lib.EVP_PKEY_CTX_new_from_name.restype = vp
        lib.EVP_PKEY_CTX_new_from_pkey.argtypes = [vp, vp, cp]
        lib.EVP_PKEY_CTX_new_from_pkey.restype = vp
        lib.EVP_PKEY_CTX_free.argtypes = [vp]
        lib.EVP_PKEY_CTX_free.restype = None
        lib.EVP_PKEY_fromdata_init.argtypes = [vp]
        lib.EVP_PKEY_fromdata_init.restype = ci
        lib.EVP_PKEY_fromdata.argtypes = [vp, ctypes.POINTER(vp), ci, vp]
        lib.EVP_PKEY_fromdata.restype = ci
        lib.EVP_PKEY_public_check.argtypes = [vp]
        lib.EVP_PKEY_public_check.restype = ci
        lib.EVP_PKEY_derive_init.argtypes = [vp]
        lib.EVP_PKEY_derive_init.restype = ci
        lib.EVP_PKEY_derive_set_peer.argtypes = [vp, vp]
        lib.EVP_PKEY_derive_set_peer.restype = ci
        lib.EVP_PKEY_derive.argtypes = [vp, vp, ctypes.POINTER(cs)]
        lib.EVP_PKEY_derive.restype = ci

        lib.EVP_CIPHER_CTX_new.argtypes = []
        lib.EVP_CIPHER_CTX_new.restype = vp
        lib.EVP_CIPHER_CTX_free.argtypes = [vp]
        lib.EVP_CIPHER_CTX_free.restype = None
        lib.EVP_aes_128_gcm.argtypes = []
        lib.EVP_aes_128_gcm.restype = vp
        lib.EVP_EncryptInit_ex.argtypes = [vp, vp, vp, vp, vp]
        lib.EVP_EncryptInit_ex.restype = ci
        lib.EVP_DecryptInit_ex.argtypes = [vp, vp, vp, vp, vp]
        lib.EVP_DecryptInit_ex.restype = ci
        lib.EVP_CIPHER_CTX_ctrl.argtypes = [vp, ci, ci, vp]
        lib.EVP_CIPHER_CTX_ctrl.restype = ci
        lib.EVP_EncryptUpdate.argtypes = [vp, vp, ctypes.POINTER(ci), vp, ci]
        lib.EVP_EncryptUpdate.restype = ci
        lib.EVP_EncryptFinal_ex.argtypes = [vp, vp, ctypes.POINTER(ci)]
        lib.EVP_EncryptFinal_ex.restype = ci
        lib.EVP_DecryptUpdate.argtypes = [vp, vp, ctypes.POINTER(ci), vp, ci]
        lib.EVP_DecryptUpdate.restype = ci
        lib.EVP_DecryptFinal_ex.argtypes = [vp, vp, ctypes.POINTER(ci)]
        lib.EVP_DecryptFinal_ex.restype = ci

    class _KeyBox:
        def __init__(self, lib: Any, ptr: int):
            self._lib = lib
            self.ptr = ptr

        def __del__(self) -> None:
            if getattr(self, "ptr", None):
                self._lib.EVP_PKEY_free(self.ptr)
                self.ptr = None

    def p256_keygen(self) -> tuple[Any, bytes]:
        pkey = self._lib.EVP_PKEY_Q_keygen(None, None, b"EC", b"P-256")
        if not pkey:
            raise RuntimeError("OpenSSL P-256 keygen failed")
        box = self._KeyBox(self._lib, pkey)
        buf = ctypes.create_string_buffer(65)
        out_len = ctypes.c_size_t(0)
        if self._lib.EVP_PKEY_get_octet_string_param(
            pkey, b"encoded-pub-key", buf, 65, ctypes.byref(out_len)
        ) != 1 or out_len.value != 65 or buf.raw[0] != 0x04:
            raise RuntimeError("OpenSSL P-256 public key export failed")
        return box, buf.raw

    def _import_pub(self, pub65: bytes) -> Any:
        if len(pub65) != 65 or pub65[0] != 0x04:
            raise ValueError("invalid P-256 public key")
        lib = self._lib
        bld = lib.OSSL_PARAM_BLD_new()
        if not bld:
            raise RuntimeError("OSSL_PARAM_BLD_new failed")
        params = None
        ctx = None
        chk = None
        pkey = ctypes.c_void_p(0)
        try:
            pub_buf = ctypes.create_string_buffer(pub65, 65)
            if (lib.OSSL_PARAM_BLD_push_utf8_string(bld, b"group", b"prime256v1", 0) != 1
                    or lib.OSSL_PARAM_BLD_push_octet_string(bld, b"pub", pub_buf, 65) != 1):
                raise ValueError("failed building EC pubkey params")
            params = lib.OSSL_PARAM_BLD_to_param(bld)
            ctx = lib.EVP_PKEY_CTX_new_from_name(None, b"EC", None)
            if (not params or not ctx
                    or lib.EVP_PKEY_fromdata_init(ctx) != 1
                    or lib.EVP_PKEY_fromdata(ctx, ctypes.byref(pkey), self._EVP_PKEY_PUBLIC_KEY, params) != 1):
                raise ValueError("invalid P-256 peer public key")
            chk = lib.EVP_PKEY_CTX_new_from_pkey(None, pkey, None)
            if not chk or lib.EVP_PKEY_public_check(chk) != 1:
                lib.EVP_PKEY_free(pkey)
                raise ValueError("P-256 peer public key failed validation")
            return self._KeyBox(lib, pkey.value)
        finally:
            if chk:
                lib.EVP_PKEY_CTX_free(chk)
            if ctx:
                lib.EVP_PKEY_CTX_free(ctx)
            if params:
                lib.OSSL_PARAM_free(params)
            lib.OSSL_PARAM_BLD_free(bld)

    def p256_ecdh(self, priv: Any, peer_pub65: bytes) -> bytes:
        peer = self._import_pub(peer_pub65)
        lib = self._lib
        ctx = lib.EVP_PKEY_CTX_new_from_pkey(None, priv.ptr, None)
        if not ctx:
            raise RuntimeError("EVP_PKEY_CTX_new_from_pkey failed")
        try:
            out = ctypes.create_string_buffer(32)
            out_len = ctypes.c_size_t(32)
            if (lib.EVP_PKEY_derive_init(ctx) != 1
                    or lib.EVP_PKEY_derive_set_peer(ctx, peer.ptr) != 1
                    or lib.EVP_PKEY_derive(ctx, out, ctypes.byref(out_len)) != 1
                    or out_len.value != 32):
                raise ValueError("OpenSSL P-256 ECDH failed")
            return out.raw
        finally:
            lib.EVP_PKEY_CTX_free(ctx)

    def aes128_gcm_seal(self, key16: bytes, nonce12: bytes, aad: bytes, plain: bytes) -> bytes:
        lib = self._lib
        ctx = lib.EVP_CIPHER_CTX_new()
        if not ctx:
            raise RuntimeError("EVP_CIPHER_CTX_new failed")
        try:
            if (lib.EVP_EncryptInit_ex(ctx, lib.EVP_aes_128_gcm(), None, None, None) != 1
                    or lib.EVP_CIPHER_CTX_ctrl(ctx, self._EVP_CTRL_AEAD_SET_IVLEN, 12, None) != 1
                    or lib.EVP_EncryptInit_ex(ctx, None, None, key16, nonce12) != 1):
                raise RuntimeError("AES-128-GCM init failed")
            outl = ctypes.c_int(0)
            if aad:
                if lib.EVP_EncryptUpdate(ctx, None, ctypes.byref(outl), aad, len(aad)) != 1:
                    raise RuntimeError("AES-128-GCM AAD failed")
            ct_buf = ctypes.create_string_buffer(max(1, len(plain)))
            if plain:
                if lib.EVP_EncryptUpdate(ctx, ct_buf, ctypes.byref(outl), plain, len(plain)) != 1:
                    raise RuntimeError("AES-128-GCM encrypt failed")
            fin_buf = ctypes.create_string_buffer(16)
            finl = ctypes.c_int(0)
            if lib.EVP_EncryptFinal_ex(ctx, fin_buf, ctypes.byref(finl)) != 1:
                raise RuntimeError("AES-128-GCM final failed")
            tag = ctypes.create_string_buffer(16)
            if lib.EVP_CIPHER_CTX_ctrl(ctx, self._EVP_CTRL_AEAD_GET_TAG, 16, tag) != 1:
                raise RuntimeError("AES-128-GCM tag failed")
            return ct_buf.raw[:outl.value] + fin_buf.raw[:finl.value] + tag.raw
        finally:
            lib.EVP_CIPHER_CTX_free(ctx)

    def aes128_gcm_open(self, key16: bytes, nonce12: bytes, aad: bytes, ct_and_tag: bytes) -> bytes:
        if len(ct_and_tag) < 16:
            raise ValueError("AES-128-GCM ciphertext truncated")
        ct = ct_and_tag[:-16]
        tag = ctypes.create_string_buffer(ct_and_tag[-16:], 16)
        lib = self._lib
        ctx = lib.EVP_CIPHER_CTX_new()
        if not ctx:
            raise RuntimeError("EVP_CIPHER_CTX_new failed")
        try:
            if (lib.EVP_DecryptInit_ex(ctx, lib.EVP_aes_128_gcm(), None, None, None) != 1
                    or lib.EVP_CIPHER_CTX_ctrl(ctx, self._EVP_CTRL_AEAD_SET_IVLEN, 12, None) != 1
                    or lib.EVP_DecryptInit_ex(ctx, None, None, key16, nonce12) != 1):
                raise RuntimeError("AES-128-GCM decrypt init failed")
            outl = ctypes.c_int(0)
            if aad:
                if lib.EVP_DecryptUpdate(ctx, None, ctypes.byref(outl), aad, len(aad)) != 1:
                    raise ValueError("AES-128-GCM AAD failed")
            pt_buf = ctypes.create_string_buffer(max(1, len(ct)))
            if ct:
                if lib.EVP_DecryptUpdate(ctx, pt_buf, ctypes.byref(outl), ct, len(ct)) != 1:
                    raise ValueError("AES-128-GCM decrypt failed")
            if lib.EVP_CIPHER_CTX_ctrl(ctx, self._EVP_CTRL_AEAD_SET_TAG, 16, tag) != 1:
                raise ValueError("AES-128-GCM set tag failed")
            fin_buf = ctypes.create_string_buffer(16)
            finl = ctypes.c_int(0)
            if lib.EVP_DecryptFinal_ex(ctx, fin_buf, ctypes.byref(finl)) != 1:
                raise ValueError("AES-128-GCM tag verification failed")
            return pt_buf.raw[:outl.value] + fin_buf.raw[:finl.value]
        finally:
            lib.EVP_CIPHER_CTX_free(ctx)


_CRYPTO_BACKEND: Any = None


def get_crypto_backend(prefer: Optional[str] = None) -> Any:
    global _CRYPTO_BACKEND
    if prefer == "cryptography":
        return _CryptographyBackend()
    if prefer == "openssl-ctypes":
        return _CtypesOpenSSLBackend()
    if _CRYPTO_BACKEND is None:
        try:
            _CRYPTO_BACKEND = _CryptographyBackend()
        except ImportError:
            _CRYPTO_BACKEND = _CtypesOpenSSLBackend()
    return _CRYPTO_BACKEND


# ---- Bond persistence (~/.config/epass/ble-bonds.json, 0600) ----

def default_bond_path() -> Path:
    xdg = os.environ.get("XDG_CONFIG_HOME")
    base = Path(xdg) if xdg else Path.home() / ".config"
    return base / "epass" / "ble-bonds.json"


class BondStore:
    def __init__(self, path: Optional[Path] = None):
        self.path = Path(path) if path is not None else default_bond_path()

    def load_all(self) -> dict[str, dict]:
        if not self.path.is_file():
            return {}
        try:
            raw = json.loads(self.path.read_text("utf-8"))
        except Exception:
            return {}
        if not isinstance(raw, dict):
            return {}
        bonds = raw.get("bonds", raw) if "version" in raw else raw
        if not isinstance(bonds, dict):
            return {}
        return {k.lower(): v for k, v in bonds.items() if isinstance(k, str) and isinstance(v, dict)}

    def save_all(self, bonds: dict[str, dict]) -> None:
        self.path.parent.mkdir(parents=True, exist_ok=True)
        payload = {"version": 1, "bonds": bonds}
        tmp = self.path.with_suffix(".json.tmp")
        fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        try:
            with os.fdopen(fd, "w", encoding="utf-8") as fh:
                json.dump(payload, fh, ensure_ascii=False, indent=2)
                fh.write("\n")
        except Exception:
            try:
                tmp.unlink()
            except OSError:
                pass
            raise
        os.chmod(tmp, 0o600)
        os.replace(tmp, self.path)
        os.chmod(self.path, 0o600)

    def get(self, device_id: str) -> Optional[dict]:
        return self.load_all().get(device_id.lower())

    def put(self, device_id: str, record: dict) -> None:
        bonds = self.load_all()
        bonds[device_id.lower()] = dict(record)
        self.save_all(bonds)

    def delete(self, device_id: str) -> bool:
        bonds = self.load_all()
        key = device_id.lower()
        if key not in bonds:
            return False
        del bonds[key]
        self.save_all(bonds)
        return True

    def clear(self) -> None:
        self.save_all({})


# ---- Session AEAD & Protocol Math ----

class SessionCipher:
    def __init__(self, k_c2s: bytes, k_s2c: bytes, conn_salt: bytes, crypto: Any = None):
        if len(k_c2s) != 16 or len(k_s2c) != 16 or len(conn_salt) != 4:
            raise ValueError("invalid session key material")
        self.k_c2s = k_c2s
        self.k_s2c = k_s2c
        self.conn_salt = conn_salt
        self.crypto = crypto or get_crypto_backend()
        self.c2s_seq = {i: 0 for i in range(2, 10)}
        self.s2c_seq = {i: 0 for i in range(2, 10)}
        self._s2c_cache: dict[int, tuple[int, bytes, bytes]] = {}

    def _nonce_aad(self, direction: int, chr_id: int, seq: int) -> tuple[bytes, bytes]:
        seq_le = struct.pack("<I", seq)
        nonce = bytes([direction, chr_id, 0, 0]) + self.conn_salt + seq_le
        aad = bytes([direction, chr_id]) + seq_le
        return nonce, aad

    def seal_c2s(self, chr_id: int, plain: bytes) -> bytes:
        if chr_id not in self.c2s_seq:
            raise ValueError(f"unsupported encrypted characteristic id: {chr_id}")
        seq = self.c2s_seq[chr_id] + 1
        if seq >= 0xFFFFFFFF:
            raise BleSecurityError("session sequence exhausted")
        nonce, aad = self._nonce_aad(0x00, chr_id, seq)
        ct_tag = self.crypto.aes128_gcm_seal(self.k_c2s, nonce, aad, plain)
        self.c2s_seq[chr_id] = seq
        return struct.pack("<I", seq) + ct_tag

    def open_s2c(self, chr_id: int, pkt: bytes, *, allow_cached_repeat: bool = False) -> bytes:
        if chr_id not in self.s2c_seq:
            raise ValueError(f"unsupported encrypted characteristic id: {chr_id}")
        if len(pkt) < AEAD_OVERHEAD:
            raise BleSecurityError("AEAD packet truncated")
        seq = struct.unpack_from("<I", pkt, 0)[0]
        if seq == 0 or seq == 0xFFFFFFFF:
            raise BleSecurityError("invalid AEAD sequence")
        cached = self._s2c_cache.get(chr_id)
        if allow_cached_repeat and cached is not None and seq == cached[0]:
            if pkt == cached[1]:
                return cached[2]
            raise BleSecurityError("replayed AEAD packet with modified ciphertext")
        if seq <= self.s2c_seq[chr_id]:
            raise BleSecurityError(f"AEAD replay/out-of-order seq={seq} <= {self.s2c_seq[chr_id]}")
        nonce, aad = self._nonce_aad(0x01, chr_id, seq)
        try:
            plain = self.crypto.aes128_gcm_open(self.k_s2c, nonce, aad, pkt[4:])
        except Exception as exc:
            raise BleSecurityError("AEAD authentication failed") from exc
        self.s2c_seq[chr_id] = seq
        if allow_cached_repeat:
            self._s2c_cache[chr_id] = (seq, bytes(pkt), plain)
        return plain


def compute_pair_commit(pk_s: bytes, pk_c: bytes, ns: bytes) -> bytes:
    return sha256(b"epass-ble-commit-v1" + pk_s + pk_c + ns)


def compute_nc_code(dev_mac: bytes, pk_c: bytes, pk_s: bytes, nc: bytes, ns: bytes) -> str:
    digest = sha256(b"epass-ble-nc-v1" + dev_mac + pk_c + pk_s + nc + ns)
    val = struct.unpack_from(">I", digest, 0)[0] % 1000000
    return f"{val:06d}"


def derive_pair_keys(
    mode: int,
    dev_mac: bytes,
    pk_c: bytes,
    pk_s: bytes,
    nc: bytes,
    ns: bytes,
    z: bytes,
    ticket: Optional[bytes] = None,
) -> tuple[bytes, bytes, bytes, bytes, bytes]:
    salt = nc + ns
    ikm = z + (ticket if mode == PAIR_MODE_QR else b"")
    info = b"epass-ble-pair-v1" + bytes([mode]) + dev_mac + pk_c + pk_s
    okm = hkdf_sha256(salt, ikm, info, 100)
    return okm[0:32], okm[32:48], okm[48:64], okm[64:96], okm[96:100]


def derive_resume_keys(
    dev_mac: bytes,
    bond_id: bytes,
    pk_c: bytes,
    pk_s: bytes,
    conn_salt: bytes,
    nc: bytes,
    ns: bytes,
    z: bytes,
    ltk: bytes,
) -> tuple[bytes, bytes, bytes]:
    salt = nc + ns
    ikm = z + ltk
    info = b"epass-ble-resume-v1" + dev_mac + bond_id + pk_c + pk_s + conn_salt
    okm = hkdf_sha256(salt, ikm, info, 64)
    return okm[0:16], okm[16:32], okm[32:64]


def _check_auth_error(pkt: bytes) -> None:
    if len(pkt) >= 2 and pkt[0] == OP_ERROR:
        code = pkt[1]
        name = ERROR_NAMES.get(code, f"0x{code:02x}")
        raise BleSecurityError(f"BLE 认证错误：{name} (0x{code:02x})", code)


# ---- Encrypted BleakClient Wrapper ----

class EncryptedBleClient:
    """Drop-in async wrapper around BleakClient implementing ePass BLE v1 auth + AEAD."""

    def __init__(
        self,
        raw_client: Any,
        *,
        bond_store: Optional[BondStore] = None,
        crypto: Any = None,
        timeout: float = 20.0,
    ):
        self._raw = raw_client
        self.bond_store = bond_store or BondStore()
        self.crypto = crypto or get_crypto_backend()
        self.timeout = timeout
        self.hello: Optional[dict] = None
        self.device_id: Optional[str] = None
        self.cipher: Optional[SessionCipher] = None
        self._auth_queue: asyncio.Queue[bytes] = asyncio.Queue()
        self._auth_subscribed = False
        self._notify_callbacks: dict[str, Callable] = {}

    @property
    def is_connected(self) -> bool:
        return bool(self._raw.is_connected)

    @property
    def address(self) -> str:
        return getattr(self._raw, "address", "")

    @property
    def services(self) -> Any:
        return getattr(self._raw, "services", None)

    @property
    def mtu_size(self) -> int:
        return int(getattr(self._raw, "mtu_size", 23) or 23)

    @property
    def _backend(self) -> Any:
        return getattr(self._raw, "_backend", None)

    def max_plaintext_chunk(self, char_uuid: str = UART_RX_UUID) -> int:
        # OTA uses acknowledged writes. BlueZ can keep the no-response limit
        # at 20 bytes after negotiating a larger MTU.
        if char_uuid == OTA_UPLOAD_UUID and self.mtu_size > 23:
            return max(1, min(MAX_PLAINTEXT, self.mtu_size - 3 - AEAD_OVERHEAD))
        att_payload = 0
        services = self.services
        if services is not None:
            ch = services.get_characteristic(char_uuid)
            val = getattr(ch, "max_write_without_response_size", 0)
            if isinstance(val, int) and val > 0:
                att_payload = val
        if att_payload <= 0:
            att_payload = max(20, self.mtu_size - 3)
        return max(1, min(MAX_PLAINTEXT, att_payload - AEAD_OVERHEAD))

    async def _acquire_mtu(self) -> int:
        acquire = getattr(self._backend, "_acquire_mtu", None)
        if acquire is not None:
            try:
                await acquire()
            except Exception:
                pass
        return self.mtu_size

    async def _ensure_auth_notify(self) -> None:
        if self._auth_subscribed:
            return
        while not self._auth_queue.empty():
            try:
                self._auth_queue.get_nowait()
            except asyncio.QueueEmpty:
                break

        def _on_auth(_sender: Any, data: bytearray) -> None:
            self._auth_queue.put_nowait(bytes(data))

        await self._raw.start_notify(AUTH_UUID, _on_auth)
        self._auth_subscribed = True

    async def _stop_auth_notify(self) -> None:
        if not self._auth_subscribed:
            return
        self._auth_subscribed = False
        if self._raw.is_connected:
            try:
                await self._raw.stop_notify(AUTH_UUID)
            except Exception:
                pass

    async def _auth_exchange(self, payload: bytes, timeout: Optional[float] = None) -> bytes:
        await self._ensure_auth_notify()
        while not self._auth_queue.empty():
            try:
                self._auth_queue.get_nowait()
            except asyncio.QueueEmpty:
                break
        await self._raw.write_gatt_char(AUTH_UUID, payload, response=True)
        try:
            return await asyncio.wait_for(self._auth_queue.get(), timeout or self.timeout)
        except asyncio.TimeoutError:
            # Fallback read in case notification raced with subscribe.
            return bytes(await self._raw.read_gatt_char(AUTH_UUID))

    async def read_hello(self) -> dict:
        await self._acquire_mtu()
        raw = bytes(await self._raw.read_gatt_char(AUTH_UUID))
        info = json.loads(raw.decode("utf-8"))
        ver = info.get("v", info.get("ver")) if isinstance(info, dict) else None
        if not isinstance(info, dict) or ver != 1 or "id" not in info:
            raise BleSecurityError(f"无效的 HELLO 响应：{raw!r}")
        dev_id = str(info["id"]).lower()
        alias = info["name"] if "name" in info else info.get("alias", "")
        normalized = dict(info)
        normalized["v"] = 1
        normalized["id"] = dev_id
        normalized["alias"] = str(alias or "")
        normalized["default_name"] = str(info.get("default_name") or f"EPASS-{dev_id[-4:].upper()}")
        self.hello = normalized
        self.device_id = dev_id
        return normalized

    async def resume(self, bond: Optional[dict] = None) -> dict:
        hello = self.hello or await self.read_hello()
        dev_id = str(hello["id"]).lower()
        dev_mac = bytes.fromhex(dev_id)
        if bond is None:
            bond = self.bond_store.get(dev_id)
        if not bond:
            raise UnknownBondError(dev_id)
        bond_id = bytes.fromhex(bond["bond_id"])
        ltk = bytes.fromhex(bond["ltk"])

        priv, pk_c = self.crypto.p256_keygen()
        nc = secrets.token_bytes(16)
        init_pkt = bytes([OP_RESUME_INIT, 0x01]) + bond_id + nc + pk_c
        ack = await self._auth_exchange(init_pkt)
        _check_auth_error(ack)
        if len(ack) != 103 or ack[0] != OP_RESUME_ACK or ack[1] != 0x00:
            raise BleSecurityError(f"无效的 RESUME_ACK：{ack.hex()}")
        conn_salt = ack[2:6]
        ns = ack[6:22]
        pk_s = ack[22:87]
        tag_s = ack[87:103]

        z = self.crypto.p256_ecdh(priv, pk_s)
        k_c2s, k_s2c, k_conf = derive_resume_keys(
            dev_mac, bond_id, pk_c, pk_s, conn_salt, nc, ns, z, ltk
        )
        expected_s = hmac_sha256(k_conf, b"S2C" + nc + ns)[:16]
        if not hmac.compare_digest(expected_s, tag_s):
            raise BleSecurityError("RESUME 设备认证校验失败", ERR_AUTH_FAILED)

        tag_c = hmac_sha256(k_conf, b"C2S" + nc + ns)[:16]
        ok_pkt = await self._auth_exchange(bytes([OP_RESUME_FIN]) + tag_c)
        _check_auth_error(ok_pkt)
        if len(ok_pkt) != 2 or ok_pkt[0] != OP_AUTH_OK or ok_pkt[1] != 0x00:
            raise BleSecurityError(f"无效的 AUTH_OK：{ok_pkt.hex()}")

        self.cipher = SessionCipher(k_c2s, k_s2c, conn_salt, self.crypto)
        # Keep stored alias/address fresh.
        updated = dict(bond)
        if hello.get("alias") is not None:
            updated["alias"] = hello["alias"]
        if hello.get("default_name"):
            updated["default_name"] = hello["default_name"]
        if self.address:
            updated["last_address"] = self.address
        self.bond_store.put(dev_id, updated)
        return updated

    async def pair(
        self,
        mode: int,
        *,
        ticket: Optional[bytes] = None,
        client_name: Optional[str] = None,
        on_nc_code: Optional[Callable[[str, dict], Any]] = None,
        on_rescue_wait: Optional[Callable[[dict], Any]] = None,
        confirm_timeout: float = 35.0,
    ) -> dict:
        hello = self.hello or await self.read_hello()
        dev_id = str(hello["id"]).lower()
        dev_mac = bytes.fromhex(dev_id)
        if mode == PAIR_MODE_QR:
            if not ticket or len(ticket) != 16:
                raise ValueError("MODE_QR 需要 16 字节 ticket")
        elif mode not in (PAIR_MODE_NC, PAIR_MODE_RESCUE):
            raise ValueError(f"不支持的配对模式：{mode}")

        name_bytes = sanitize_client_name(client_name)
        priv, pk_c = self.crypto.p256_keygen()
        init_pkt = bytes([OP_PAIR_INIT, 0x01, mode]) + pk_c + bytes([len(name_bytes)]) + name_bytes
        commit_pkt = await self._auth_exchange(init_pkt)
        _check_auth_error(commit_pkt)
        if len(commit_pkt) != 99 or commit_pkt[0] != OP_PAIR_COMMIT or commit_pkt[1] != mode:
            raise BleSecurityError(f"无效的 PAIR_COMMIT：{commit_pkt.hex()}")
        pk_s = commit_pkt[2:67]
        commit = commit_pkt[67:99]

        nc = secrets.token_bytes(16)
        reveal_pkt = await self._auth_exchange(bytes([OP_PAIR_NONCE]) + nc)
        _check_auth_error(reveal_pkt)
        if len(reveal_pkt) != 17 or reveal_pkt[0] != OP_PAIR_REVEAL:
            raise BleSecurityError(f"无效的 PAIR_REVEAL：{reveal_pkt.hex()}")
        ns = reveal_pkt[1:17]

        if not hmac.compare_digest(compute_pair_commit(pk_s, pk_c, ns), commit):
            raise BleSecurityError("PAIR 承诺校验失败（可能遭遇中间人攻击）", ERR_AUTH_FAILED)

        z = self.crypto.p256_ecdh(priv, pk_s)
        ltk, k_c2s, k_s2c, k_conf, conn_salt = derive_pair_keys(
            mode, dev_mac, pk_c, pk_s, nc, ns, z, ticket
        )
        if mode == PAIR_MODE_NC and on_nc_code is not None:
            code = compute_nc_code(dev_mac, pk_c, pk_s, nc, ns)
            res = on_nc_code(code, hello)
            if asyncio.iscoroutine(res):
                await res
        elif mode == PAIR_MODE_RESCUE and on_rescue_wait is not None:
            res = on_rescue_wait(hello)
            if asyncio.iscoroutine(res):
                await res

        existing = self.bond_store.get(dev_id)
        prev_bond_id = bytes.fromhex(existing["bond_id"]) if existing and existing.get("bond_id") else bytes(8)
        tag_c = hmac_sha256(k_conf, b"PAIR-C2S" + nc + ns)[:16]
        status_pkt = await self._auth_exchange(bytes([OP_PAIR_CONFIRM]) + prev_bond_id + tag_c)
        _check_auth_error(status_pkt)

        if len(status_pkt) == 2 and status_pkt[0] == OP_PAIR_STATUS and status_pkt[1] == 0x01:
            deadline = time.monotonic() + confirm_timeout
            while True:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise BleSecurityError("等待设备端配对确认超时", ERR_TIMEOUT)
                try:
                    status_pkt = await asyncio.wait_for(self._auth_queue.get(), min(remaining, 1.0))
                except asyncio.TimeoutError:
                    polled = bytes(await self._raw.read_gatt_char(AUTH_UUID))
                    if len(polled) == 2 and polled[0] == OP_PAIR_STATUS and polled[1] == 0x01:
                        continue
                    status_pkt = polled
                _check_auth_error(status_pkt)
                if len(status_pkt) >= 2 and status_pkt[0] == OP_PAIR_STATUS and status_pkt[1] == 0x01:
                    continue
                break

        if len(status_pkt) != 26 or status_pkt[0] != OP_PAIR_STATUS or status_pkt[1] != 0x00:
            raise BleSecurityError(f"无效的 PAIR_STATUS：{status_pkt.hex()}")
        bond_id = status_pkt[2:10]
        tag_s = status_pkt[10:26]
        expected_s = hmac_sha256(k_conf, b"PAIR-S2C" + bond_id + nc + ns)[:16]
        if not hmac.compare_digest(expected_s, tag_s):
            raise BleSecurityError("PAIR 设备确认标签校验失败", ERR_AUTH_FAILED)

        self.cipher = SessionCipher(k_c2s, k_s2c, conn_salt, self.crypto)
        record = {
            "device_id": dev_id,
            "bond_id": bond_id.hex(),
            "ltk": ltk.hex(),
            "alias": hello.get("alias") or "",
            "default_name": hello.get("default_name") or f"EPASS-{dev_id[-4:].upper()}",
            "last_address": self.address,
            "paired_at": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        }
        self.bond_store.put(dev_id, record)
        return record

    async def connect(self) -> None:
        await self._raw.connect()
        self.cipher = None
        self.hello = None
        self._auth_subscribed = False
        await self.resume()

    async def disconnect(self) -> None:
        await self._stop_auth_notify()
        self.cipher = None
        await self._raw.disconnect()

    async def __aenter__(self) -> "EncryptedBleClient":
        await self._raw.__aenter__()
        try:
            await self.resume()
        except Exception:
            await self._stop_auth_notify()
            await self._raw.__aexit__(None, None, None)
            raise
        return self

    async def __aexit__(self, exc_type: Any, exc: Any, tb: Any) -> Any:
        await self._stop_auth_notify()
        self.cipher = None
        return await self._raw.__aexit__(exc_type, exc, tb)

    async def read_gatt_char(self, char_specifier: Any, **kwargs: Any) -> bytearray:
        cid = chr_id_for_uuid(char_specifier)
        raw = bytes(await self._raw.read_gatt_char(char_specifier, **kwargs))
        if cid is None:
            return bytearray(raw)
        if self.cipher is None:
            raise BleSecurityError("BLE 会话尚未认证")
        plain = self.cipher.open_s2c(cid, raw, allow_cached_repeat=(cid == 4))
        return bytearray(plain)

    async def write_gatt_char(self, char_specifier: Any, data: bytes | bytearray, response: bool = False, **kwargs: Any) -> None:
        cid = chr_id_for_uuid(char_specifier)
        payload = bytes(data)
        if cid is not None:
            if self.cipher is None:
                raise BleSecurityError("BLE 会话尚未认证")
            payload = self.cipher.seal_c2s(cid, payload)
        await self._raw.write_gatt_char(char_specifier, payload, response=response, **kwargs)

    async def start_notify(self, char_specifier: Any, callback: Callable, **kwargs: Any) -> None:
        cid = chr_id_for_uuid(char_specifier)
        if cid is None:
            await self._raw.start_notify(char_specifier, callback, **kwargs)
            return
        if self.cipher is None:
            raise BleSecurityError("BLE 会话尚未认证")

        def wrapped(sender: Any, data: bytearray) -> None:
            if self.cipher is None:
                return
            plain = self.cipher.open_s2c(cid, bytes(data), allow_cached_repeat=False)
            callback(sender, bytearray(plain))

        key = str(getattr(char_specifier, "uuid", char_specifier)).lower()
        self._notify_callbacks[key] = wrapped
        await self._raw.start_notify(char_specifier, wrapped, **kwargs)

    async def stop_notify(self, char_specifier: Any, **kwargs: Any) -> None:
        key = str(getattr(char_specifier, "uuid", char_specifier)).lower()
        self._notify_callbacks.pop(key, None)
        await self._raw.stop_notify(char_specifier, **kwargs)
