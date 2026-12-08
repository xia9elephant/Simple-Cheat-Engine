# Simple-Cheat-Engine

[English](#english) | [简体中文](#简体中文)

---

## English

### Introduction
**Simple-Cheat-Engine** is a lightweight, open-source memory scanner and modifier designed specifically for beginners and non-technical users. Unlike traditional tools that require users to understand data types (like 4-byte integers or floats) or memory addresses, this tool simplifies the process into a "search and modify" experience.

### Features
- **Zero Technical Knowledge Required**: No need to select data types, hex formats, or understand memory pointers.
- **Multi-Type Parallel Scanning**: Automatically scans for int32, float, double, and other common data types simultaneously in the background.
- **Smart Filtering**: Just input the changed value to automatically filter out invalid addresses.
- **Minimalist GUI**: A clean, compact interface inspired by Cheat Engine, but stripped of all advanced, confusing options. Only shows the current values and modification inputs.
- **Process Filtering**: Lists only programs with visible windows, hiding messy system background processes.

### Build & Usage
1. Clone the repository.
2. Compile `main.cpp` using a C++ compiler (MSVC or MinGW). Ensure `MemoryScanner.h` is in the same directory.
3. Run the generated `.exe` as Administrator.
4. Select the target program, input the current value, change it in the game/app, and input the new value to filter.
5. Double-click the "Modify to" column to change the value.

*Note: This tool is intended for single-player/offline games and educational purposes. It does not support bypassing anti-cheat systems or modifying encrypted values.*

---

## 简体中文

### 简介
**Simple-Cheat-Engine** 是一个专为小白和非技术人员设计的轻量级开源内存扫描与修改工具。传统的修改工具需要用户理解数据类型（如4字节整数、浮点数）或内存地址，而本工具将整个过程简化为极简的“搜索与修改”体验。

### 核心特性
- **零门槛使用**：无需选择数据类型、无需了解十六进制、无需接触内存指针。
- **多类型并行扫描**：底层自动同时对 int32、float、double 等常见类型进行扫描，用户只需输入数值。
- **傻瓜式筛选**：数值改变后，只需重新输入新数值，程序会自动利用底层类型过滤掉无效结果。
- **极简 GUI**：借鉴了 Cheat Engine 的紧凑布局，但砍掉了所有复杂的高级选项。界面上只有“当前数值”和“修改为”。
- **进程过滤**：自动过滤无界面的系统后台进程，列表清爽不眼花。

### 编译与使用说明
1. 克隆本仓库到本地。
2. 使用 C++ 编译器（MSVC 或 MinGW）编译 `main.cpp`（确保 `MemoryScanner.h` 在同级目录）。
3. 以**管理员身份**运行生成的 `.exe` 文件。
4. 选择你要修改的程序（建议先选有可视界面的单机游戏或测试程序）。
5. 输入程序中看到的当前数值点击扫描；在程序中使数值发生变化后，输入新数值再次筛选。
6. 在列表的“修改为”列双击输入新数值，点击“应用修改”即可生效。

*注意：本工具仅限用于单机游戏、离线程序或编程学习测试。不支持破解加密数值，也无法绕过任何网络游戏的反作弊系统。*
