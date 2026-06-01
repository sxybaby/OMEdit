@REM # 1. 创建基础Python环境
conda create -n omedit python=3.8 -y

@REM # 2. 激活环境
conda activate omedit

@REM # 3. 安装编译工具
conda install cmake ninja git -y

@REM # 4. 安装Qt相关库（注意：暂时不安装qtwebengine以避免版本冲突）
conda install qt=5.15.* -y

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

set CONDA_PREFIX=C:\Users\ginux\.conda\envs\omedit
cmake -S .. -B . -G "Visual Studio 16 2019" -A x64 -DCMAKE_BUILD_TYPE=Debug -DOM_WITH_CONDA=ON -DOM_USE_CCACHE=OFF -DOM_ENABLE_GUI_CLIENTS=ON -DOM_OMEDIT_ENABLE_QTWEBENGINE=ON -DOM_OMC_ENABLE_FORTRAN=OFF -DOM_OMC_ENABLE_IPOPT=OFF -DCMAKE_INSTALL_PREFIX=F:\0104-Modelica\0103-modelica\OMEdit_win\install

cmake --build . --config Debug --parallel 12
