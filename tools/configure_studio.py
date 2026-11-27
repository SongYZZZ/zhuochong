"""Synchronize project-local CDT options with the SparkLife SCons build."""
import os
from pathlib import Path
import re
import xml.etree.ElementTree as ET

root = Path(__file__).resolve().parents[1]
studio = Path(os.environ.get("RTT_STUDIO_HOME", r"D:\RT-ThreadStudio"))
gcc = studio / "repo/Extract/ToolChain_Support_Packages/ARM/GNU_Tools_for_ARM_Embedded_Processors/5.4.1/bin"
path = root / ".cproject"
tree = ET.parse(path)
# Retained experiment-six CDT metadata excluded these newly used source files.
hal = "libraries/STM32F4xx_HAL/STM32F4xx_HAL_Driver/Src/stm32f4xx_hal_"
active = {
    "libraries/HAL_Drivers/drv_spi.c",
    "libraries/HAL_Drivers/drv_soft_i2c.c",
    "libraries/HAL_Drivers/drv_sdio.c",
    "libraries/STM32F4xx_HAL/STM32F4xx_HAL_Driver/Src/stm32f4xx_ll_sdmmc.c",
    "rt-thread/components/dfs",
    "rt-thread/components/drivers/sdio",
    "rt-thread/components/drivers/spi",
    "rt-thread/components/drivers/wlan",
    "rt-thread/components/net",
    *(hal + name + ".c" for name in ("spi", "qspi", "i2c", "i2c_ex", "rtc",
                                    "rtc_ex", "i2s", "i2s_ex", "sai", "sai_ex", "sd")),
}
for entry in tree.findall(".//sourceEntries/entry"):
    excludes = [p.lstrip("/") for p in entry.get("excluding", "").split("|") if p]
    excludes = [p for p in excludes if p not in active]
    entry.set("excluding", "|".join(dict.fromkeys(excludes + ["tests", "build", "Debug", "tools"])))
for option in tree.iter("option"):
    kind = option.get("superClass", "")
    if kind.endswith(".command.prefix"):
        option.set("value", gcc.as_posix() + "/arm-none-eabi-")
    if kind.endswith(".optimization.level"):
        option.set("value", kind + ".more")
    if kind.endswith(".c.linker.libs"):
        if not any(value.get("value") == "m" for value in option.findall("listOptionValue")):
            ET.SubElement(option, "listOptionValue", {"builtIn": "false", "value": "m"})
# The old CDT toolchain expects ASCII, project-relative include paths.
for node in tree.iter():
    value = node.get("value", "")
    match = re.fullmatch(r'"\$\{workspace_loc:/+\$\{ProjName\}(.*?)\}"', value)
    if match:
        suffix = match.group(1).lstrip("/")
        node.set("value", '"../' + suffix + '"' if suffix else '".."')
path.write_text('<?xml version="1.0" encoding="UTF-8" standalone="no"?>\n'
                '<?fileVersion 4.0.0?>\n' + ET.tostring(tree.getroot(), encoding="unicode"),
                encoding="utf-8")
print("Studio project configured: " + str(root))
