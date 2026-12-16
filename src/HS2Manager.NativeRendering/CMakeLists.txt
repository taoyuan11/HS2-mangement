cmake_minimum_required(VERSION 3.24)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(HS2ManagerNativeRendering LANGUAGES C CXX)
    enable_testing()
    add_subdirectory(../HS2Manager.NativeScene ${CMAKE_CURRENT_BINARY_DIR}/scene)
endif()
add_library(
    hs2_rendering STATIC
    Device/GraphicsDevice.cpp
    Device/GpuResources.cpp
    Shaders/ShaderMetadata.cpp
    Shaders/ShaderReader.cpp
    Materials/NativeMaterialPass.cpp
    Geometry/NativeGpuMeshDeformer.cpp
    PostProcessing/NativeFullscreenPass.cpp
    Materials/GpuMaterialComposer.cpp
    Materials/GpuCharacterAppearance.cpp
    Materials/IndependentMaterial.cpp
    Lighting/NativeSkybox.cpp
    Lighting/NativeDirectionalShadows.cpp
    Pipeline/FrameBindings.cpp
    Pipeline/NativeDeferredRenderer.cpp
    Pipeline/NativeHairPass.cpp
    Pipeline/NativeForwardRenderer.cpp
    PostProcessing/NativePostSettings.cpp
    PostProcessing/NativePostProcessor.cpp
    PostProcessing/NativeAntialiasing.cpp
    PostProcessing/NativeMotion.cpp
    PostProcessing/NativeScreenEffects.cpp
    Pipeline/NativeFramePipeline.cpp
    Pipeline/IndependentFrame.cpp
)
target_compile_features(hs2_rendering PUBLIC cxx_std_20)
target_compile_definitions(hs2_rendering PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(hs2_rendering PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# The preview uses only shaders built from this repository. Avoid compiling the large
# material shader each time the desktop viewer or the offline renderer is launched.
cmake_host_system_information(
    RESULT hs2_kits
    QUERY WINDOWS_REGISTRY "HKLM/SOFTWARE/Microsoft/Windows Kits/Installed Roots" VALUE KitsRoot10
)
find_program(
    HS2_FXC fxc
    HINTS "${hs2_kits}/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
          "${hs2_kits}/bin/${CMAKE_SYSTEM_VERSION}/x64" "$ENV{WindowsSdkVerBinPath}/x64"
    REQUIRED
)
set(hs2_shader "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/Independent.hlsl")
set(hs2_bytecode "${CMAKE_CURRENT_BINARY_DIR}/independent")
file(MAKE_DIRECTORY "${hs2_bytecode}")
set(hs2_blob_source "typedef unsigned char BYTE;\n")
set(hs2_blob_api "#pragma once\nextern \"C\" {\n")
foreach(entry VS BackVS PS BackPS StudioPS BakePS DepthPS FiberFrontPS FiberDensityPS ReducePS BrightPS SoftPS LensPS ContactPS CoveragePS)
    if(entry MATCHES "VS$")
        set(profile vs_5_0)
    else()
        set(profile ps_5_0)
    endif()
    set(header "${hs2_bytecode}/Independent${entry}.h")
    add_custom_command(
        OUTPUT "${header}"
        COMMAND "${HS2_FXC}" /nologo /O3 /E ${entry} /T ${profile} /Vn Independent${entry} /Fh "${header}" "${hs2_shader}"
        DEPENDS "${hs2_shader}"
        VERBATIM
    )
    target_sources(hs2_rendering PRIVATE "${header}")
    string(APPEND hs2_blob_source "#include \"Independent${entry}.h\"\n"
           "const unsigned Independent${entry}Size = sizeof(Independent${entry});\n")
    string(APPEND hs2_blob_api "extern const unsigned char Independent${entry}[];\n"
           "extern const unsigned Independent${entry}Size;\n")
endforeach()
# Compile the byte arrays once as C data. Including them in the frame pipeline makes
# MSVC reprocess hundreds of thousands of initializer expressions on every edit.
file(CONFIGURE OUTPUT "${hs2_bytecode}/Bytecode.c" CONTENT "${hs2_blob_source}" @ONLY)
file(CONFIGURE OUTPUT "${hs2_bytecode}/IndependentBytecode.h" CONTENT "${hs2_blob_api}}\n" @ONLY)
target_sources(hs2_rendering PRIVATE "${hs2_bytecode}/Bytecode.c")
target_include_directories(hs2_rendering PRIVATE "${hs2_bytecode}")
target_link_libraries(hs2_rendering PUBLIC hs2_scene d3d11 dxgi d3dcompiler windowscodecs ole32)
if(MSVC)
    target_compile_options(hs2_rendering PRIVATE /W4 /permissive- /utf-8 /EHsc)
endif()
add_executable(hs2_rendering_checks ../../tests/HS2Manager.CppRenderingChecks/RenderingChecks.cpp)
target_link_libraries(hs2_rendering_checks PRIVATE hs2_rendering)
target_compile_options(hs2_rendering_checks PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
add_test(NAME cpp_rendering COMMAND hs2_rendering_checks)
add_executable(
    hs2_render_definition_checks ../../tests/HS2Manager.CppRenderingChecks/RenderDefinition.cpp
                                 ../../tests/HS2Manager.CppRenderingChecks/FrozenDefinition.cpp
)
target_compile_options(hs2_render_definition_checks PRIVATE /utf-8 /W4 /EHsc)
target_link_libraries(hs2_render_definition_checks PRIVATE hs2_rendering)
if(TARGET hs2_character)
    add_executable(hs2_render_frame_checks ../../tests/HS2Manager.CppRenderingChecks/RenderFrame.cpp)
    target_compile_options(hs2_render_frame_checks PRIVATE /utf-8 /W4 /EHsc)
    target_link_libraries(hs2_render_frame_checks PRIVATE hs2_rendering hs2_character)
endif()
