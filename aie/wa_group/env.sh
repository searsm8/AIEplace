# source this before make x86sim / aiesim. Meow.
export XILINX_VITIS=/tools/Xilinx/Vitis/2022.2
source /tools/Xilinx/Vitis/2022.2/settings64.sh
export PLATFORM_REPO_PATHS=$HOME/xilinx_local/opt/xilinx/platforms
# v++/aiecompiler packaging trips on the Windows PATH that WSL appends
export PATH=$(echo $PATH | tr ':' '\n' | grep -v '^/mnt/' | paste -sd:)
