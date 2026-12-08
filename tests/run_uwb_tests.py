"""Build and run the production UWB scheduler with a 24-device simulated radio.

Windows: python tests/run_uwb_tests.py
Requires Visual Studio C++ build tools and a Windows 10 SDK.
"""
from pathlib import Path
import hashlib
import os
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
VS_ROOTS = [Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "Microsoft Visual Studio",
            Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Microsoft Visual Studio"]
compilers = sorted(p for root in VS_ROOTS if root.exists()
                   for p in root.glob("*/*/VC/Tools/MSVC/*/bin/HostX64/x64/cl.exe"))
if not compilers:
    sys.exit("Visual Studio x64 C compiler not found")
compiler = compilers[-1]
tools = compiler.parents[3]
sdk = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Windows Kits/10"
versions = sorted(p.name for p in (sdk / "Include").iterdir()
                  if (p / "ucrt").is_dir() and (sdk / "Lib" / p.name / "ucrt/x64").is_dir())
if not versions:
    sys.exit("Windows SDK not found")
version = versions[-1]
environment = os.environ.copy()
environment["PATH"] = str(compiler.parent) + os.pathsep + environment.get("PATH", "")
environment["INCLUDE"] = os.pathsep.join(str(p) for p in (
    tools / "include", sdk / "Include" / version / "ucrt",
    sdk / "Include" / version / "shared", sdk / "Include" / version / "um"))
environment["LIB"] = os.pathsep.join(str(p) for p in (
    tools / "lib/x64", sdk / "Lib" / version / "ucrt/x64", sdk / "Lib" / version / "um/x64"))
build = ROOT / "tests/.build"
build.mkdir(exist_ok=True)
peer = ROOT.parent / "UWBJZ/APP/dw_app"
# Compile the actual UART handler against the radio adapter mocks. Do not keep
# a second copy of its parsing/formatting implementation in the test suite.
def rate_handler(path):
    source = path.read_text(encoding="utf-8")
    start = source.index("DbgResult_t Cmd_UwbRate(uint8_t Argc, char *Argv[])\n{")
    return source[start:source.index("\n}\n", start) + 3]

handler = rate_handler(ROOT / "app/source/app_cmd.c")
if peer.is_dir() and handler != rate_handler(ROOT.parent / "UWBJZ/APP/uwb/app_cmd.c"):
    sys.exit("Tag and anchor UART rate handlers differ")
(build / "uwb_rate_command.inc").write_text(handler, encoding="utf-8")
for name in ("uwb_net.h", "uwb_net.c", "uwb_net_port.c", "uwb_net_phy.h"):
    if peer.is_dir():
        tag_digest = hashlib.sha256((ROOT / "app/dw_app" / name).read_bytes()).digest()
        anchor_digest = hashlib.sha256((peer / name).read_bytes()).digest()
        if tag_digest != anchor_digest:
            sys.exit(f"Tag and anchor copies differ: {name}")
if peer.is_dir():
    expected_spi = (ROOT / "app/platform/deca_spi.c").read_text(encoding="utf-8").replace(
        '#include "bsp_gpio.h"', '#include "BSP_spi.h"').replace("hspi2", "hSPI3")
    actual_spi = (ROOT.parent / "UWBJZ/APP/platform/deca_spi.c").read_text(encoding="utf-8")
    if expected_spi != actual_spi:
        sys.exit("Tag and anchor SPI implementations differ beyond board mapping")
exe = build / "test_uwb_net.exe"
for role in (0, 1):
    phy_exe = build / f"test_uwb_phy_{role}.exe"
    subprocess.run([str(compiler), "/nologo", "/utf-8", "/std:c11", "/W4", "/WX", "/O2",
                    f"/DUWB_NETWORK_BOARD_ROLE={role}",
                    "/I" + str(ROOT / "tests/phy_stubs"),
                    "/I" + str(ROOT / "app/dw_app"), "/I" + str(ROOT / "app/decadriver"),
                    str(ROOT / "tests/test_uwb_phy.c"), "/Fo" + build.as_posix() + "/",
                    "/Fe" + str(phy_exe)], env=environment, cwd=build, check=True)
    subprocess.run([str(phy_exe)], env=environment, cwd=build, check=True)
subprocess.run([str(compiler), "/nologo", "/utf-8", "/std:c11", "/W4", "/WX", "/O2",
                "/I" + str(ROOT / "app/dw_app"), str(ROOT / "app/dw_app/uwb_net.c"),
                str(ROOT / "tests/test_uwb_net.c"), "/Fo" + build.as_posix() + "/",
                "/Fe" + str(exe)], env=environment, cwd=build, check=True)
subprocess.run([str(exe)], env=environment, cwd=build, check=True)
for board in (("tag", "anchor") if peer.is_dir() else ("tag",)):
    spi_exe = build / f"test_spi_mutex_{board}.exe"
    defines = ["/DTEST_ANCHOR_SPI"] if board == "anchor" else []
    subprocess.run([str(compiler), "/nologo", "/utf-8", "/std:c11", "/W4", "/WX", "/O2",
                    *defines, "/I" + str(ROOT / "tests/spi_stubs"),
                    "/I" + str(ROOT / "app/decadriver"),
                    str(ROOT / "tests/test_spi_mutex.c"), "/Fo" + build.as_posix() + "/",
                    "/Fe" + str(spi_exe)], env=environment, cwd=build, check=True)
    subprocess.run([str(spi_exe)], env=environment, cwd=build, check=True)
irq_exe = build / "test_irq_timing.exe"
subprocess.run([str(compiler), "/nologo", "/utf-8", "/std:c11", "/W4", "/WX", "/O2",
                "/I" + str(ROOT / "bsp/include"), "/I" + str(ROOT / "app/include"),
                "/I" + str(ROOT / "app/decadriver"), str(ROOT / "tests/test_irq_timing.c"),
                "/Fo" + build.as_posix() + "/", "/Fe" + str(irq_exe)],
               env=environment, cwd=build, check=True)
subprocess.run([str(irq_exe)], env=environment, cwd=build, check=True)
for link_only in (0, 1):
    for role in (0, 1):
        port_exe = build / f"test_net_port_{role}_{link_only}.exe"
        subprocess.run([str(compiler), "/nologo", "/utf-8", "/std:c11", "/W4", "/WX", "/O2",
                        f"/DUWB_NETWORK_BOARD_ROLE={role}", f"/DUWB_NET_LINK_STATS_ONLY={link_only}",
                        "/I" + str(ROOT / "app/dw_app"), "/I" + str(ROOT / "app/decadriver"),
                        str(ROOT / "tests/test_net_port.c"), str(ROOT / "app/dw_app/uwb_net.c"),
                        "/Fo" + build.as_posix() + "/", "/Fe" + str(port_exe)],
                       env=environment, cwd=build, check=True)
        subprocess.run([str(port_exe)], env=environment, cwd=build, check=True)
