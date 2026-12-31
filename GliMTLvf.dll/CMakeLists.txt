# Metal renderer driver for macOS (docs/PLAN.md "Metal renderer"; in work), linked into the exe: its
# table is GLI_g_stDriverMTL (src/driver/mtl_drv.m, GLI/Specif/GLI_Drivers.h), chosen by ubi.ini
# (GLI_DllFile=GliMTL, GLI_Dll=Metal). The Vulkan driver's form: its own files (src/) are the device
# layer, the rest is GliShared.

add_library(GliMTLvf STATIC
  src/driver/mtl_drv.m
  src/device/mtl_dev.m
  src/render/mtl_draw.m
  src/texture/mtl_tex.m)
# objects are retained and released by hand: they live in the driver's own structures
target_compile_options(GliMTLvf PRIVATE -fno-objc-arc)
target_include_directories(GliMTLvf PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_SOURCE_DIR}/Rayman2.exe/include)
target_link_libraries(GliMTLvf PUBLIC GliShared "-framework Metal" "-framework QuartzCore" "-framework Foundation")
