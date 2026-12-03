# GPU 核心与显存频率命令行工具

`gpu-clock.exe` 面向 Windows 10／Windows 11 x64。它可以列出当前 PCI 图形设备、查询指定显卡名称，并对驱动支持的 NVIDIA／AMD 显卡设置核心或显存降频，或恢复厂商默认值。候选档位为 5%、10%、15%、20%，实际可用档位由驱动决定。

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
| `list` | TSV 列表。列为序号、厂商、名称、Windows PnP 实例 ID，以及核心调频状态或不可用原因。 |
| `count` | 当前枚举到的 PCI 图形设备数量。 |
| `name --gpu INDEX` | 指定序号的显卡名称。 |
| `status --gpu INDEX --domain DOMAIN` | 查询所选时钟域的频率配置、默认基准和可用档位。 |
| `set --gpu INDEX --domain DOMAIN --reduce PERCENT` | 写入所选时钟域的频率配置，并读回确认。 |
| `reset --gpu INDEX --domain DOMAIN` | 将所选时钟域的频率配置写回厂商默认值，并读回确认。 |

`status`、`set` 和 `reset` 均须显式指定时钟域。核心使用 `--domain core`，显存使用 `--domain memory`。旧脚本若用于核心调频，请补上 `--domain core`。省略时，工具会输出 `Specify --domain core or --domain memory.` 并返回退出码 `2`。

序号从 **0** 开始。设备变化时先重新运行 `list` 确认序号。脚本可以把 `--gpu INDEX` 换成 `--id "PNP_INSTANCE_ID"`，使用 `list` 输出的完整实例 ID。PowerShell 里请给 ID 加引号，因为它可能包含 `&`。硬件或系统变更后，重新确认 ID。

设备清单来自 Windows 的当前 PCI 显示设备。Intel 等设备可查数量和名称，调频由 NVIDIA／AMD 后端提供。Windows 软件适配器和远程显示适配器排除在计数之外。

## 档位与生效周期

- **NVIDIA** 用 NVAPI 报告的核心或显存 Boost 作为计算基准，用 NVML 写入对应时钟域的 P0 频率偏移。目标降幅取 `默认 Boost × 档位百分比` 的最近整数 MHz，显存偏移写入前按下文换算。`reset` 把对应时钟域的 P0 偏移恢复为 0。
- **AMD** 核心使用 ADLX `ManualGraphicsTuning2_1`，显存使用 `ManualVRAMTuning2_1`。百分比档位依据驱动报告的出厂最高频率计算，并按允许步长对齐。`reset` 写回所选时钟域的默认最高值或默认偏移。核心的当前最低频率也会约束核心档位。
- `set` 每次从厂商默认基准计算，同一档位重复执行不会叠加。`status` 中，`mode=offset` 的 `current_mhz`／`default_mhz` 是偏移量，`mode=maximum` 中这两项是最高频率配置。`reference_mhz` 是计算百分比用的默认频率。`presets` 是根据当前可读能力和范围筛出的候选档位，最终成功以写入和读回为准。
- `set` 退出后设置继续生效，直到 `reset`、其他调频软件覆盖或驱动清除。频率设置影响同一张卡上的所有应用。系统重启、驱动重载或 GPU 重置后，用 `status` 确认当前值。
- 档位定义的是配置目标，实际运行频率会随负载、温度、功耗和 Boost 动态变化。`reset` 写回厂商默认值。测试前如果曾手动超频，恢复后的值以厂商默认配置为准。

## 支持范围与排错

- NVIDIA 需要驱动提供 NVML 的时钟偏移接口。设置百分比还需要 NVAPI 返回所选时钟域的 Boost 基准。写入若令驱动报告的基准发生变化，工具会报错并尝试写回之前的设置。
- AMD 需要兼容的 ADLX 运行时。部分核心调频接口只报告默认偏移，这时仍可恢复该偏移，但 `presets=none`。显存调频要求 ADLX 提供可读取的出厂最高频率。旧 ADL Overdrive 接口不在当前支持范围。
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

## 显存调频

先用 `status` 查看显存可用档位，再在管理员 PowerShell 中设置和恢复。示例以第 0 张卡的 5% 档为例。

~~~powershell
$gpuClock = '.\build\gpu-clock.exe'
& $gpuClock status --gpu 0 --domain memory
& $gpuClock set --gpu 0 --domain memory --reduce 5
& $gpuClock status --gpu 0 --domain memory
& $gpuClock reset --gpu 0 --domain memory
& $gpuClock status --gpu 0 --domain memory
~~~

- `presets` 显示驱动当前允许的显存档位。选择超出允许范围的档位会返回退出码 `4`。
- NVIDIA 显存偏移按 DDR 传输率单位写入。显存时钟每下降 1 MHz，需要写入 2 个偏移单位。此时 `status` 会显示 `offset_units_per_mhz=2`，`current_mhz` 是驱动返回的原始偏移，`reference_mhz` 是显存时钟基准。
- 显存降频和恢复都只写显存频率配置。如果 AMD 驱动要求先重置整套调优设置，工具会报错，请检查 AMD Software 的自动调优设置。

[NVIDIA NVML 偏移接口](https://docs.nvidia.com/deploy/nvml-api/api/group__nvmlDeviceQueries.html#group__nvmldevicequeries_1gae18e14077ea35602b8b4cc2b7b1cad3a) · [AMD ADLX 显存调频接口](https://github.com/GPUOpen-LibrariesAndSDKs/ADLX/blob/32b5a740d42295c5dfe9026b9f52683da0f3af91/SDK/Include/IGPUManualVRAMTuning.h)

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

重复设置核心 10% 仍是 −250 MHz，默认核心 Boost 读数在各档保持 2497 MHz。

显存在同一台机器上的 D3D11 离屏负载结果如下。每段取 7 个 P0 样本的中位数。

| 操作 | 显存偏移读回（NVML 原始单位） | 实际显存时钟 |
| --- | ---: | ---: |
| 设置前 | 0 | 14,001 MHz |
| 设为 5% | −1400 | 13,301 MHz |
| 恢复默认 | 0 | 14,001 MHz |

重复设置显存 5% 得到相同读回。10%、15%、20% 超出本机驱动允许的显存偏移范围，均返回 `4`。每次写入或恢复后都用独立进程读取两个时钟域，核心偏移始终为 0。也验证了设备数量、按序号和 ID 查询、无效参数和权限检查。

Windows 10、AMD、GTX 1080、RTX 3080 Ti 笔记本和多张物理显卡的实机验证待做。游戏崩溃率需另外用实际场景测试。

[NVIDIA NVML 偏移接口](https://docs.nvidia.com/deploy/nvml-api/api/group__nvmlDeviceQueries.html#group__nvmldevicequeries_1gae18e14077ea35602b8b4cc2b7b1cad3a) · [AMD ADLX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/ADLX/tree/32b5a740d42295c5dfe9026b9f52683da0f3af91)
