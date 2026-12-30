# Sean-demo 1.2.0

Sean-demo 是 Windows 桌面 Dock、启动台和通知组件的定制版。本版以 Lume 1.2.0
正式发布的完整客户端源码为基底，整合了图标、分割线、启动台分类与材质、顶部通知、
多屏壁纸、触摸板切换和画中画收起等本地定制。

## 安装与源码

安装包在本仓库的 [Releases](https://github.com/Sean-Mister/Sean-demo/releases) 页面。
请从发行页面下载安装包，不要安装上游 Lume 安装器来升级这个定制版。
源码和后续定制均保存在本仓库。上游发布新版本时，按
[更新流程](UPDATING.md) 先合并源码，再构建新的 Sean-demo。

## 本地构建

需要 Visual Studio 2022 Build Tools、CMake、Ninja、Python 及 Inno Setup 6。
本地还需具备单独许可的播放器和任务栏运行依赖；构建脚本从现有运行目录复制
这些依赖，不复制用户设置或个人文件。

```powershell
.\Build-SeanDock.ps1 -OldRuntime 'C:\path\to\current\runtime' -Installer
# 修改源码后，一次构建、安装并重启本机运行版
.\Build-SeanDock.ps1 -Install
```

默认构建生成独立运行目录和安装包；`-Install` 会安装并重启当前运行版。测试与版本升级可参见
[UPDATING.md](UPDATING.md) 和上游 [BUILDING.md](BUILDING.md)。

## 来源与许可

本项目包含来自 [Lume Desktop](https://github.com/HLoongDev/Lumedesktop)
的代码，遵循 [GNU AGPL-3.0](LICENSE)。版权归原作者及各贡献者所有。
第三方组件的许可见 [THIRD-PARTY.md](THIRD-PARTY.md)。
Sean-demo 使用独立品牌，未获得上游官方签名或官方支持。
