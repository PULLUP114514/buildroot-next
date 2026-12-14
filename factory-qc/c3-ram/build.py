#!/usr/bin/env python3
import argparse
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess

HERE = Path(__file__).resolve().parent


def build(host, work, output, ble=False):
    owner = HERE.parents[1] / "package/epass-bmc-firmware/build.py"
    spec = importlib.util.spec_from_file_location("bmc_build", owner)
    bmc_build = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(bmc_build)
    sdk = host / "opt/esp-idf"
    env = bmc_build.build_environment(sdk)
    env["EPASS_QC_RADIO"] = "ble" if ble else ""
    cmake = shutil.which("cmake", path=env["PATH"])
    if cmake is None:
        raise RuntimeError("C3 RAM 构建需要 CMake")
    work.mkdir(parents=True, exist_ok=True)
    defaults = (HERE / "sdkconfig.defaults").read_bytes()
    if ble:
        defaults += (HERE / "ble.defaults").read_bytes()
    stamp = work / "qc-sdkconfig.defaults"
    if not (work / "sdkconfig").is_file() or not stamp.is_file() or stamp.read_bytes() != defaults:
        (work / "sdkconfig").write_bytes(defaults)
        stamp.write_bytes(defaults)
    subprocess.run([cmake, "-S", HERE, "-B", work, "-G", "Ninja",
                    f"-DCMAKE_MAKE_PROGRAM={host}/bin/ninja", f"-DPYTHON={sdk}/venv/bin/python",
                    "-DIDF_TARGET=esp32c3", "-Didf_target=esp32c3", f"-DSDKCONFIG={work}/sdkconfig",
                    f"-DSDKCONFIG_DEFAULTS={HERE}/sdkconfig.defaults", "-DPROJECT_VER=qc-1",
                    "-DPYTHON_DEPS_CHECKED=1"], env=env, check=True)
    subprocess.run([cmake, "--build", work, "--parallel", str(min(os.cpu_count() or 1, 12))],
                   env=env, check=True)
    config = set((work / "sdkconfig").read_text().splitlines())
    if not {"CONFIG_APP_BUILD_TYPE_RAM=y", "CONFIG_APP_BUILD_TYPE_PURE_RAM_APP=y"} <= config or (
            "CONFIG_ESP_SYSTEM_ALLOW_RTC_FAST_MEM_AS_HEAP=y" in config):
        raise ValueError("C3 固件未使用预期的普通 SRAM 配置")
    if ble and (not {"CONFIG_BT_ENABLED=y", "CONFIG_BT_CONTROLLER_ONLY=y", "CONFIG_BT_CTRL_BLE_SCAN=y"} <= config or config & {
            "CONFIG_BT_CTRL_BLE_ADV=y",
            "CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE=y", "CONFIG_ESP_PHY_INIT_DATA_IN_PARTITION=y",
            "CONFIG_BT_CTRL_LE_LOG_EN=y", "CONFIG_ESP_WIFI_NVS_ENABLED=y"}):
        raise ValueError("BLE 控制器或非持久 PHY 配置不符")
    from loader import parse_image
    data = (work / "epass_qc_ram.bin").read_bytes()
    parse_image(data)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    for name in ("host-dir", "build-dir", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--ble", action="store_true")
    args = parser.parse_args()
    build(args.host_dir.resolve(), args.build_dir.resolve(), args.output.resolve(), args.ble)
