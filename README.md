# eLabsim 峰峰值测量小工具

eLabSim 的 C++ 二次开发模块，用来实时测量两路信号的峰峰值（Vpp）以及它们之间的比值，适合高频电子线路实验中快速读取电压放大倍数。

eLabsim 自带的示波器和万用表刷新比较慢，有时需要等上十几秒，所以写了这个小工具。它每秒刷新 10 次，调节实验参数后很快就能看到结果，记录实验数据也方便一些。

## 下载

到 [Releases](https://github.com/Bit-Walker/eLabsim_Vpp/releases) 页面下载最新的：

- `eLabsim_IN1_Vpp.dll`：模块本体，加载时选择这个文件；
- `eLabsim_Vpp.zip`：打包好的 DLL、说明文档和截图，方便离线保存。

## 使用方法

### 1. 加载工具

在 eLabsim 中拖出 **C++ & Matlab 二次开发模块**，关闭仿真电源后双击模块。

![二次开发模块](images/module.webp)

选择 DLL，找到下载好的 `eLabsim_IN1_Vpp.dll` 文件，点击“加载”，再点击“确定”即可。如果没有弹出测量窗口，可以点击“显示算法界面”。

![DLL 加载界面](images/load.webp)

### 2. 接线

二次开发模块的黄色端子不能直接连接射频线，这里可以借用双平衡混频模块做一下转接。

使用混频模块下半部分的两个接口：

- P5（本振输入）接待测信号，TP7 接 IN1。
- P4（射频输入）接另一路待测信号，TP4 接 IN2。

这里只是借用混频模块的接口，不需要使用它的混频功能。下面是单调谐小信号放大实验中的接线示例。

![实验接线示例](images/wiring.webp)

### 3. 开始测量

接好线后启动仿真，就可以在小工具的窗口中直接看到测量结果。

![测量窗口](images/display.webp)

窗口上方是 IN1 和 IN2 两路信号的峰峰值，下方是两路信号的比值。

例如，测量放大电路时，可以将 IN1 接输入信号，IN2 接输出信号，这样右下角的 **IN2 / IN1** 就是电压放大倍数。图中的放大倍数约为 29.97 倍。

之后只需要调节实验参数，等读数稳定后直接记录数据即可。

注意：比值计算要求分母是非零的有效信号；显示的峰峰值经过舍入，用屏幕上的数值手动计算时末位可能存在差异。

## 测量原理

- 每路信号各自维护一个长度为 4096 个采样的滑动窗口，保存最近的采样值；
- 每个仿真步，`LtDLLMain` 把 IN1、IN2 的采样值送入两个通道的环形缓冲区；
- 界面线程每 100 ms 取一次数，对窗口内的采样求最大值与最小值之差得到峰峰值，再计算 `IN1 / IN2` 和 `IN2 / IN1`；
- 还没有收到采样时电压显示“未上电”，比值显示“—”。

## 从源码构建

需要以下环境：

- LLVM 的 `clang++` 和 `lld-link`；
- MSYS2 ucrt64 的 Windows 头文件目录，提供 `windows.h` 等头文件；
- Windows SDK 10 的 x86 库，提供 `kernel32.lib`、`user32.lib`、`gdi32.lib`。

在仓库根目录运行：

```bat
build.bat
```

构建成功后会在根目录生成 `eLabsim_IN1_Vpp.dll`。脚本里的路径默认指向常见安装位置，和本机不一致时可以用环境变量覆盖：

| 变量 | 含义 | 默认值 |
|---|---|---|
| `LLVM_BIN` | 包含 `clang++.exe`、`lld-link.exe` 的目录 | `%ProgramFiles%\LLVM\bin` |
| `WININC` | 包含 `windows.h` 的头文件目录 | `C:\msys64\ucrt64\include` |
| `WINLIB` | Windows SDK x86 库目录 | 自动使用最新版本 |

例如：

```bat
set LLVM_BIN=D:\LLVM\bin
set WININC=D:\msys64\ucrt64\include
build.bat
```

## 导出接口

模块是 32 位 x86 DLL，导出函数使用 `__cdecl` 调用约定，名字不加修饰，列表见 `eLabsim_IN1_Vpp.def`。

| 函数 | 说明 |
|---|---|
| `void* LtCreateObject()` | 创建模块实例并弹出测量窗口，返回模块句柄；内存不足时返回 `nullptr` |
| `void LtDestroyObject(void* obj)` | 销毁实例，等待界面线程退出后释放资源 |
| `void LtResetModule(void* obj)` | 清空两路采样窗口 |
| `void LtShowWindow(void* obj)` | 显示测量窗口：已隐藏则重新唤出，尚未创建则创建 |
| `void LtDLLMain(void* obj, void* reserved, double* Din, double* Dout)` | 每个仿真步调用一次；`Din[0]` 是 IN1，`Din[1]` 是 IN2，单位 V；遇到 NaN 或无穷大时整步忽略；第 2 个参数保留，`Dout` 不写入 |

## 目录结构

| 路径 | 说明 |
|---|---|
| `eLabsim_IN1_Vpp.cpp` | 模块源码，采样窗口、比值计算和 Win32 界面都在这里 |
| `eLabsim_IN1_Vpp.def` | 导出函数定义 |
| `build.bat` | 构建脚本 |
| `images/` | README 中用到的截图 |

## 许可证

[MIT](LICENSE)
