"""Release compatibility shared by the Buildroot packer and epntool."""
import re

PLATFORM = "srgncity"
SCHEMA = 3
ARCH = "riscv64"
ABI = 1


def compatibility(value, *, firmware=False):
    fields = {"platforms", "arch"}
    if not firmware:
        fields.add("abi")
    if not isinstance(value, dict) or set(value) != fields:
        raise ValueError("兼容条件字段不完整或包含未知条件")
    result = {}
    for key, pattern in (("platforms", r"[a-z][a-z0-9_-]{0,31}"), ("arch", r"[a-z0-9][a-z0-9_-]{0,31}")):
        entries = value[key]
        if (not isinstance(entries, list) or not entries
                or not all(isinstance(v, str) and re.fullmatch(pattern, v) for v in entries)
                or len(set(entries)) != len(entries)):
            raise ValueError(f"无效的兼容条件：{key}")
        result[key] = sorted(entries)
    if len(result["arch"]) != 1 or firmware and len(result["platforms"]) != 1:
        raise ValueError("每个制品只对应一种架构，固件只对应一个平台")
    if not firmware:
        versions = value["abi"]
        if (not isinstance(versions, list) or not versions or
                not all(type(v) is int and 1 <= v <= 65535 for v in versions) or
                len(set(versions)) != len(versions) or max(versions) - min(versions) >= 256):
            raise ValueError("ABI 必须是非空、无重复的正整数列表，取值 1..65535，跨度小于 256")
        result["abi"] = sorted(versions)
    return result


def dependencies(spec):
    versions = spec["abi"]
    if len(versions) == 1:
        return [f"epass-abi={versions[0]}"]
    lo, hi = versions[0], versions[-1]
    # apk 对多个依赖求交集，用闭区间和冲突项保留不连续的版本集合。
    return [f"epass-abi>={lo}", f"epass-abi<={hi}",
            *(f"!epass-abi={v}" for v in range(lo + 1, hi) if v not in versions)]


def tags(spec):
    return [f"epass-platform-{platform}" for platform in spec["platforms"]]


def matches(spec, platform, arch, abi):
    return platform in spec["platforms"] and arch in spec["arch"] and abi in spec["abi"]


def overlap(a, b):
    return all(not set(a[k]).isdisjoint(b[k]) for k in a)
