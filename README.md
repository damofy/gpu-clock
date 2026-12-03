# GPU Core 频率命令行工具

`gpu-clock.exe` 面向 Windows 10／Windows 11 x64。它可以列出当前 PCI 图形设备、查询指定显卡名称，并对驱动支持的 NVIDIA／AMD 显卡设置 5%、10%、15%、20% 四档核心降频或恢复默认。

## 快速使用

在仓库根目录打开 PowerShell。查询可在普通终端运行。

~~~powershell
$gpuClock = '.\build\gpu-clock.exe'
& $gpuClock list
& $gpuClock count
& $gpuClock name --gpu 0
& $gpuClock status --gpu 0 --domain core
~~~

在**管理员 PowerShell** 中进入同一目录，再设置或恢复。

~~~powershell
$gpuClock = '.\build\gpu-clock.exe'
& $gpuClock set --gpu 0 --domain core --reduce 10
& $gpuClock status --gpu 0 --domain core
# 此时启动游戏。结束测试后执行恢复。
& $gpuClock reset --gpu 0 --domain core
& $gpuClock status --gpu 0 --domain core
~~~

| 命令 | 输出或作用 |
| --- | --- |
| `list` | TSV 列表。列为序号、厂商、名称、Windows PnP 实例 ID、调频状态或不可用原因。 |
| `count` | 当前枚举到的 PCI 图形设备数量。 |
| `name --gpu INDEX` | 指定序号的显卡名称。 |
| `status --gpu INDEX --domain core` | 驱动可读的核心频率配置、默认基准和可用档位。 |
| `set --gpu INDEX --domain core --reduce PERCENT` | 写入 5、10、15 或 20 档中的一档，并读回确认。 |
| `reset --gpu INDEX --domain core` | 将核心频率设置写回厂商默认值，并读回确认。 |

`status`、`set` 和 `reset` 均须显式指定 `--domain core`。升级后，请给旧脚本中的这三条命令补上该参数。省略时，工具会输出 `Specify --domain core.` 并返回退出码 `2`。

序号从 **0** 开始。设备变化时先重新运行 `list` 确认序号。脚本可以把 `--gpu INDEX` 换成 `--id "PNP_INSTANCE_ID"`，使用 `list` 输出的完整实例 ID。PowerShell 里请给 ID 加引号，因为它可能包含 `&`。硬件或系统变更后，重新确认 ID。

设备清单来自 Windows 的当前 PCI 显示设备。Intel 等设备可查数量和名称，调频由 NVIDIA／AMD 后端提供。Windows 软件适配器和远程显示适配器排除在计数之外。

## 档位与生效周期

- **NVIDIA** 用 NVAPI 报告的图形 Boost 作为计算基准，用 NVML 写入 P0 图形频率偏移。偏移量取 `默认 Boost × 档位百分比` 的最近整数 MHz，写入负值。`reset` 把 P0 偏移恢复为 0。
- **AMD** 使用 ADLX `ManualGraphicsTuning2_1`。对能读到绝对出厂最高频率的设备，按该默认值计算目标并按驱动步长对齐。`reset` 写回驱动报告的默认最高值。工具只写最高核心频率配置，当前最低核心频率会约束可选档位。
- `set` 每次从厂商默认基准计算，同一档位重复执行不会叠加。`status` 中，`mode=offset` 的 `current_mhz`／`default_mhz` 是偏移量，`mode=maximum` 中这两项是最高频率配置。`reference_mhz` 是计算百分比用的默认频率。`presets` 是根据当前可读能力和范围筛出的候选档位，最终成功以写入和读回为准。
- `set` 退出后设置继续生效，直到 `reset`、其他调频软件覆盖或驱动清除。频率设置影响同一张卡上的所有应用。系统重启、驱动重载或 GPU 重置后，用 `status` 确认当前值。
- 档位定义的是配置目标，实际运行频率会随负载、温度、功耗和 Boost 动态变化。`reset` 恢复厂商默认核心频率配置；例如测试开始前若曾手动超频，`reset` 会恢复默认核心频率而非先前的手动偏移。

## 支持范围与排错

- NVIDIA 需要驱动提供 NVML 的时钟偏移接口。设置百分比还需要 NVAPI 返回可用的图形 Boost 基准。写入若令驱动报告的基准发生变化，工具会报错并尝试写回之前的设置。
- AMD 需要 AMD 驱动提供兼容的 ADLX 运行时。某些卡或驱动只报告相对偏移，没有可确认的出厂绝对频率。这种情况下 `list`／`status` 会显示 `presets=none`，百分比档位不可用。如果驱动同时报告了有效的默认偏移，`reset` 仍可用。旧 ADL Overdrive 接口不在当前支持范围。
- 调频写入缺少驱动许可、超出允许范围或设备匹配有歧义时，程序会输出失败原因。写入失败或读回不符时会尝试恢复先前值。若提示无法确认恢复结果，先运行 `status` 检查，再按需在管理员终端运行 `reset`。
- 程序通过标准输出返回结果，通过标准错误输出失败原因。用 PowerShell 的 `$LASTEXITCODE` 判断成功。有些卡在 `list` 里显示不可调，`list` 本身仍会成功以便返回完整设备清单。

| 退出码 | 含义 |
| ---: | --- |
| 0 | 成功 |
| 2 | 命令行参数错误 |
| 3 | 找不到设备或设备匹配有歧义 |
| 4 | 驱动、功能或所选档位不支持 |
| 5 | 需要管理员权限或驱动拒绝操作 |
| 6 | 驱动接口或系统调用错误 |
| 7 | 读回不匹配，或无法确认回滚 |
| 8 | 另一个工具实例正在写入，或无法获取写入锁 |

## 显存调频（规划中）

当前发布的 CLI 仅支持 `--domain core`。显存调频计划使用独立的 `--domain memory`，以下为拟定语法，需等功能实现后才能运行。

~~~powershell
& $gpuClock status --gpu 0 --domain memory
& $gpuClock set --gpu 0 --domain memory --reduce 5
& $gpuClock reset --gpu 0 --domain memory
~~~

- `status` 计划显示显存频率基准、当前配置和可用档位。档位候选为 5%、10%、15%、20%，由显卡驱动报告的范围决定。
- `set` 计划按显存出厂默认频率计算目标，使用 NVIDIA NVML 显存偏移或 AMD ADLX 显存最高频率接口。修改作用于整张卡，实际频率随负载和驱动调节。
- `reset` 计划只恢复显存频率配置。设置和恢复需要管理员终端，并在写入后读回核对。

RTX 5060 已验证能读取显存频率和 NVML 偏移范围。显存写入、负载下的实际频率及恢复仍待实机验证。 [NVIDIA NVML 偏移接口](https://docs.nvidia.com/deploy/nvml-api/api/group__nvmlDeviceQueries.html#group__nvmldevicequeries_1gae18e14077ea35602b8b4cc2b7b1cad3a) · [AMD ADLX 显存调频接口](https://github.com/GPUOpen-LibrariesAndSDKs/ADLX/blob/32b5a740d42295c5dfe9026b9f52683da0f3af91/SDK/Include/IGPUManualVRAMTuning.h)

## 编译

需要 Visual Studio 2022 的 x64 C++ 工具链和 Windows SDK。构建会查找同级 `jx3_hd\head\DevEnv` 中的 NVML 头文件和 NVAPI R510。也可以使用独立安装的 NVIDIA SDK，在 PowerShell 中指定以下三个路径。[NVML](https://developer.nvidia.com/management-library-nvml) · [NVAPI SDK](https://github.com/NVIDIA/nvapi)

~~~powershell
$env:GPU_CLOCK_NVML_INCLUDE = 'C:\SDK\CUDA\include'
$env:GPU_CLOCK_NVAPI_INCLUDE = 'C:\SDK\nvapi'
$env:GPU_CLOCK_NVAPI_LIBRARY = 'C:\SDK\nvapi\amd64\nvapi64.lib'
~~~

首次构建需要访问 GitHub。脚本从 AMD GPUOpen 下载固定版本的 ADLX SDK，校验 SHA-256 后提取头文件到 `build\adlx-include`。运行时使用显卡驱动安装的 DLL。

~~~powershell
.\build.cmd
.\build\gpu-clock.exe --help
~~~

## 本机验证

Windows 11 26200、GeForce RTX 5060、NVIDIA 驱动 610.88。NVAPI 报告默认图形 Boost **2497 MHz**。程序每次设置后退出，再用独立进程查询。

| 档位 | 独立进程读回的 P0 偏移 |
| --- | ---: |
| 5% | −125 MHz |
| 10% | −250 MHz |
| 15% | −375 MHz |
| 20% | −499 MHz |
| 恢复默认 | 0 MHz |

重复设置 10% 仍是 −250 MHz，默认 Boost 读数在各档保持 2497 MHz。同时验证了设备数量、按序号和 ID 查询名称、无效参数以及普通权限写入错误。Windows 10、AMD、GTX 1080、RTX 3080 Ti 笔记本和多张物理显卡的实机验证待做。游戏崩溃率需另外用实际场景测试。

[NVIDIA NVML 偏移接口](https://docs.nvidia.com/deploy/nvml-api/api/group__nvmlDeviceQueries.html#group__nvmldevicequeries_1gae18e14077ea35602b8b4cc2b7b1cad3a) · [AMD ADLX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/ADLX/tree/32b5a740d42295c5dfe9026b9f52683da0f3af91)
