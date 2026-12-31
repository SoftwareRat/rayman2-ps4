# Metal renderer driver for macOS (docs/PLAN.md "Metal renderer"; in work), linked into the exe: its
# table is GLI_g_stDriverMTL (src/driver/mtl_drv.m, GLI/Specif/GLI_Drivers.h), chosen by ubi.ini
# (GLI_DllFile=GliMTL, GLI_Dll=Metal). The Vulkan driver's form: its own files (src/) are the device
# layer, the rest is GliShared. Build needs: glslc and spirv-cross (Homebrew: shaderc, spirv-cross).

find_program(R2_GLSLC glslc)
find_program(R2_SPIRV_CROSS spirv-cross)
if(NOT R2_GLSLC OR NOT R2_SPIRV_CROSS)
  message(FATAL_ERROR "R2_GLI_MTL needs glslc and spirv-cross (Homebrew: brew install shaderc spirv-cross)")
endif()

# The Vulkan driver's shaders in Metal's language, embedded as text in a generated header and
# compiled when the renderer starts: a build needs no Xcode, only its command line tools. Metal's
# clip space has y up, Vulkan's down
set(R2_MTL_GEN ${CMAKE_CURRENT_BINARY_DIR}/gen/GliMTLvf)
set(R2_MTL_SHADERS ${CMAKE_SOURCE_DIR}/GliVKvf.dll/shaders)
set(R2_MTL_TEXT)
foreach(szShader GLI_TLVertex.vert GLI_TLVertex.frag GLI_HwElement.vert)
  set(szOut ${R2_MTL_GEN}/${szShader})
  add_custom_command(OUTPUT ${szOut}.metal
    COMMAND ${CMAKE_COMMAND} -E make_directory ${R2_MTL_GEN}
    COMMAND ${R2_GLSLC} --target-env=vulkan1.2 -O -o ${szOut}.spv ${R2_MTL_SHADERS}/${szShader}
    COMMAND ${R2_SPIRV_CROSS} --msl --msl-version 20100 --flip-vert-y --output ${szOut}.metal ${szOut}.spv
    DEPENDS ${R2_MTL_SHADERS}/${szShader} ${R2_MTL_SHADERS}/GLI_HwLight.glsl
    COMMENT "GliMTLvf: ${szShader}"
    VERBATIM)
  list(APPEND R2_MTL_TEXT ${szOut}.metal)
endforeach()
list(APPEND R2_MTL_TEXT ${CMAKE_CURRENT_SOURCE_DIR}/shaders/GLI_Scale.metal)
set(R2_MTL_SHADER_H ${R2_MTL_GEN}/GLI_Shaders.h)
set(R2_MTL_EMBED ${CMAKE_SOURCE_DIR}/GliGL3vf.dll/shaders/embed.cmake)
add_custom_command(OUTPUT ${R2_MTL_SHADER_H}
  COMMAND ${CMAKE_COMMAND} "-DOUT=${R2_MTL_SHADER_H}"
          "-DNAMES=gs_a_cTLVertexShader$<SEMICOLON>gs_a_cTLFragmentShader$<SEMICOLON>gs_a_cHwElementShader$<SEMICOLON>gs_a_cScaleShaders"
          "-DFILES=$<JOIN:${R2_MTL_TEXT},$<SEMICOLON>>"
          -P ${R2_MTL_EMBED}
  DEPENDS ${R2_MTL_TEXT} ${R2_MTL_EMBED}
  COMMENT "GliMTLvf: shaders"
  VERBATIM)

add_library(GliMTLvf STATIC
  src/driver/mtl_drv.m
  src/device/mtl_dev.m
  src/render/mtl_draw.m
  src/render/mtl_hw.m
  src/texture/mtl_tex.m
  ${R2_MTL_SHADER_H})
# objects are retained and released by hand: they live in the driver's own structures
target_compile_options(GliMTLvf PRIVATE -fno-objc-arc)
target_include_directories(GliMTLvf PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_SOURCE_DIR}/Rayman2.exe/include
  ${CMAKE_CURRENT_BINARY_DIR}/gen)
target_link_libraries(GliMTLvf PUBLIC GliShared "-framework Metal" "-framework QuartzCore" "-framework Foundation")
