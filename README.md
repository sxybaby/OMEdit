# OMEdit Windows Conda + MSVC 手动构建指南

本指南提供在Windows平台上使用Miniconda和MSVC编译器手动构建OMEdit的完整步骤。

## 📋 前置要求

### 必需软件

1. **Visual Studio 2019/2022**
   - 确保安装了以下组件：
     - MSVC v143 编译器工具集
     - Windows 11 SDK
     - CMake tools for Visual Studio

2. **Miniconda 或 Anaconda**
   - 从 https://docs.conda.io/en/latest/miniconda.html 下载并安装
   - 确保添加到系统PATH

3. **Git for Windows** (可选，用于版本控制)

## 🔧 手动构建步骤

### 第一步：环境验证

**重要提醒**：
- 请在**普通 PowerShell 或 CMD** 中执行conda相关命令
- **不要**在 VS Native Tools Command Prompt 中操作conda环境
- 设置MSVC环境变量时需要在单独的步骤中完成

首先验证基础环境：

```powershell
# 验证conda可用性
conda --version

# 验证Git可用性（如果安装了）
git --version
```

### 第二步：创建和配置Conda环境
使用以下命令创建独立的conda环境：

```powershell
# 创建新环境（Python 3.8）
conda create -n omedit python=3.8 -y/3.10

# 激活环境
conda activate omedit

# 验证环境激活
echo $env:CONDA_PREFIX  # PowerShell
# 或
echo %CONDA_PREFIX%     # CMD
```

### 第三步：安装编译工具

在激活的conda环境中安装构建工具：

```powershell
@REM # 1. 创建基础Python环境
conda create -n omedit python=3.8 -y

@REM # 2. 激活环境
conda activate omedit

@REM # 3. 安装编译工具
conda install cmake ninja git -y

@REM # 4. 安装Qt相关库（注意：暂时不安装qtwebengine以避免版本冲突）
conda install qt=5.15.* -y
conda install qtwebkit -y

@REM # 5. 安装图形库
conda install openscenegraph -y

@REM # 6. 安装Python集成库
conda install pybind11 cython numpy -y

@REM # 7. 安装数学库
conda install openblas lapack boost -y

@REM # 8. 安装系统依赖库
conda install  -c conda-forge libcurl libiconv gettext zlib expat pkg-config pip -y

@REM # 9. 安装Python包
pip install pyzmq

# 验证安装
cmake --version
ninja --version
```

### 第四步：安装系统依赖

```powershell
# 安装OpenModelica
https://build.openmodelica.org/omc/builds/windows/releases/1.25/4/64bit/OpenModelica-v1.25.4-64bit.exe

# 设置环境变量 
在Windows系统下的环境变量设置中添加：
OPENMODELICAHOME=OpenModelica安装目录(无中文)

# 验证Python包
python -c "import zmq; print('pyzmq version:', zmq.zmq_version())"
```


### 第五步：CMake配置
**重要：在此步骤中需要同时满足conda环境和MSVC环境**

```powershell
# 确保在正确的命令行环境中
# 1. conda环境已激活
conda activate omedit

# 2. MSVC环境已设置（按照上一步骤）

# 3. 验证环境
echo "Conda环境: $env:CONDA_PREFIX"
cl   # 应该显示MSVC编译器信息

# 执行CMake配置
cmake -S .. -B . -G "Visual Studio 16 2019" -A x64 -DQt5_DIR="D:\Qt\5.15.2\msvc2019_64\lib\cmake\Qt5" -DCMAKE_BUILD_TYPE=Debug -DOM_WITH_CONDA=ON -DOM_USE_CCACHE=OFF -DOM_ENABLE_GUI_CLIENTS=ON -DOM_OMEDIT_ENABLE_QTWEBENGINE=ON -DOM_OMC_ENABLE_FORTRAN=OFF -DOM_OMC_ENABLE_IPOPT=OFF
```

**CMake参数说明：**
- `-DOM_WITH_CONDA=ON`: 启用conda支持
- `-DOM_USE_CCACHE=OFF`: 禁用ccache（Windows上可能有问题）
- `-DOM_OMEDIT_ENABLE_QTWEBENGINE=ON`: 启用WebEngine

### 第六步：编译构建

```powershell
# cd build_msvc
# 执行构建（可能需要较长时间）
# 调试版编译
cmake --build . --config Debug --parallel 12
# 发布版编译
cmake --build . --config Release --parallel 12
```


### 第七步：验证构建结果
```powershell
# 尝试运行OMEdit
cd install\bin
.\OMEdit.exe --version
# 或者直接启动GUI
.\OMEdit.exe
```

## 🔍 故障排除

### 常见问题及解决方案

#### 1. conda命令未找到

**问题：** `'conda' is not recognized as an internal or external command`

**解决方案：**
```powershell
# 重新初始化conda
conda init powershell
# 然后重启PowerShell
```

#### 2. MSVC编译器未找到

**问题：** `'cl' is not recognized as an internal or external command`

**解决方案：**
```powershell
# 检查Visual Studio安装路径
dir "C:\Program Files*\Microsoft Visual Studio" -Recurse -Name "vcvarsall.bat"

# 根据找到的路径重新设置环境
```

#### 3. CMake配置失败

**问题：** CMake找不到Qt或其他库

**解决方案：**
```powershell
# 检查conda环境变量
echo $env:CONDA_PREFIX
echo $env:PATH | Select-String conda

# 如果conda路径不在PATH中，重新激活环境
conda deactivate
conda activate omedit
```

#### 4. Qt组件缺失

**问题：** 找不到某些Qt模块

**解决方案：**
```powershell
# 重新安装Qt组件
conda install -c conda-forge qt=5.15.* -y --force-reinstall
```

#### 5. OpenSceneGraph未找到

**问题：** CMake找不到OSG库

**解决方案：**
```powershell
# 检查OSG安装
conda list openscenegraph

# 如果未安装，重新安装
conda install -c conda-forge openscenegraph -y
```

## 📚 深入了解

### 项目结构说明

- `CMakeLists.txt` (根目录): 主构建配置，包含conda环境检测
- `OMEdit/CMakeLists.txt`: OMEdit特定配置
- `OMEdit/OMEditLIB/CMakeLists.txt`: 核心库配置，包含Python集成
- `conda-environment.yml`: 完整的依赖环境定义

### 重要编译宏

项目使用以下编译宏来支持不同环境：

- `CONDA_BUILD`: 标识conda构建环境
- `OM_CONDA_MSVC_BUILD`: 标识conda+MSVC构建
- `OM_USE_CONDA_LIBS`: 启用conda库链接
- `GC_CONDA_BUILD`: GC库的conda特定配置

### 环境变量

构建过程中会使用以下环境变量：

- `CONDA_PREFIX`: conda环境路径
- `CMAKE_PREFIX_PATH`: CMake搜索路径（自动设置）
- `CMAKE_INCLUDE_PATH`: 包含文件搜索路径（自动设置）
- `CMAKE_LIBRARY_PATH`: 库文件搜索路径（自动设置）

## 📖 参考文档

- **详细技术方案**: `windows_conda_msvc.md` - 完整的迁移方案和技术细节
- **CMake官方文档**: https://cmake.org/documentation/
- **Conda用户指南**: https://docs.conda.io/projects/conda/en/latest/user-guide/
- **Qt文档**: https://doc.qt.io/

## ✅ 成功标志

构建成功后，您应该看到：

1. `install/bin/OMEdit.exe` 文件存在且大小合理（通常20-50MB）
2. 能够执行 `OMEdit.exe --version` 命令
3. GUI界面能够正常启动
4. 所有必要的DLL文件都在bin目录中

## 🎯 下一步

构建成功后，您可以：

1. **开发测试**: 在IDE中打开项目进行开发
2. **功能验证**: 测试OMEdit的各项功能
3. **环境备份**: 导出conda环境配置以备将来使用
   ```powershell
   conda env export -n omedit > omedit-backup.yml
   ```
4. **文档贡献**: 将遇到的问题和解决方案分享给社区

---

**注意**: 这是一个纯手动构建方案，每个步骤都需要您的主动操作和验证。这种方式虽然需要更多时间，但能让您完全了解和控制整个构建过程。

**补充**：
  - PythonEnv.h中存在一个硬编码的conda环境路径，需要根据实际情况修改
  - 不要使用中文注释，除非MSVC生成