# V80 bandwidth pilot, Coyote hardware project. Configure with
#   cmake -DFDEV_NAME=v80 -DCYT_DIR=<Coyote checkout> -DHBM_IMPL=unified|block -DACLK_F=200 <this dir>
# At the default 250 MHz Coyote's own shell (DMA, MMU, striping) misses timing with 16 card channels;
# 200 MHz still gives each 512-bit stream 12.8 GB/s, one HBM NMU's peak. Meow.
# Meow.
cmake_minimum_required(VERSION 3.16)
set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} ${CYT_DIR}/cmake)
find_package(CoyoteHW REQUIRED)

project(aieplace_v80_bw_pilot)

# 16 card streams, one per HLS channel; each is an HBM NMU. Coyote has tested up to 32 on the V80. Meow.
set(EN_STRM 0)
set(EN_MEM 1)
set(N_CARD_AXI 16)
set(N_REGIONS 1)

validation_checks_hw()

load_apps(
    VFPGA_C0_0 "src"
)

create_hw()
