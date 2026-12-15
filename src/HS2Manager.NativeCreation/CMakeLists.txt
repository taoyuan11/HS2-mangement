add_library(
    hs2_creation STATIC
    MeshDocument.cpp
    MeshTopology.cpp
    MeshSurface.cpp
    PaintDocument.cpp
    CreationProject.cpp
    CreationService.cpp
    CreationBuild.cpp
    CreationInstall.cpp
    CreationRender.cpp
    CreationIdentity.cpp
    CreationFit.cpp
    SharedAssets.cpp
)
target_compile_features(hs2_creation PUBLIC cxx_std_20)
target_include_directories(hs2_creation PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(hs2_creation PRIVATE /utf-8 /W4 /EHsc /bigobj)
target_link_libraries(hs2_creation PUBLIC hs2_asset_build)
add_executable(HS2MakerRender MakerRender.cpp)
target_compile_options(HS2MakerRender PRIVATE /utf-8 /W4 /EHsc /bigobj)
target_link_libraries(HS2MakerRender PRIVATE hs2_creation hs2_card_export)
# The renderer must follow changes in transitive scene and rendering libraries.
set_property(TARGET HS2MakerRender PROPERTY VS_GLOBAL_Link_MinimalRebuildFromTracking false)
if(BUILD_TESTING)
    # This target alone accepts development shader sources and reads reference screenshots.
    # Neither it nor its inputs are part of the standalone package.
    add_executable(hs2_maker_trials EXCLUDE_FROM_ALL ../../tests/HS2Manager.CppRenderingChecks/MakerTrials.cpp)
    target_compile_options(hs2_maker_trials PRIVATE /utf-8 /W4 /EHsc /bigobj)
    target_link_libraries(hs2_maker_trials PRIVATE hs2_creation hs2_card_export)
    set_property(TARGET hs2_maker_trials PROPERTY VS_GLOBAL_Link_MinimalRebuildFromTracking false)
    add_executable(hs2_maker_chains EXCLUDE_FROM_ALL ../../tests/HS2Manager.CppRenderingChecks/MakerChains.cpp)
    target_compile_options(hs2_maker_chains PRIVATE /utf-8 /W4 /EHsc /bigobj)
    target_link_libraries(hs2_maker_chains PRIVATE hs2_creation hs2_card_export)
    set_property(TARGET hs2_maker_chains PROPERTY VS_GLOBAL_Link_MinimalRebuildFromTracking false)
    add_library(hs2_maker_surface MODULE EXCLUDE_FROM_ALL ../../tests/HS2Manager.CppRenderingChecks/MakerSurface.cpp)
    target_compile_features(hs2_maker_surface PRIVATE cxx_std_20)
    target_compile_options(hs2_maker_surface PRIVATE /utf-8 /W4 /EHsc)
    add_executable(hs2_standalone_checks ../../tests/HS2Manager.CppCreationChecks/Standalone.cpp)
    target_compile_options(hs2_standalone_checks PRIVATE /utf-8 /W4 /EHsc /bigobj)
    target_link_libraries(hs2_standalone_checks PRIVATE hs2_creation hs2_card_export)
    set_property(TARGET hs2_standalone_checks PROPERTY VS_GLOBAL_Link_MinimalRebuildFromTracking false)
    add_test(NAME standalone_library COMMAND hs2_standalone_checks
                                             "${CMAKE_SOURCE_DIR}/src/HS2Manager.NativeScene/Resources"
    )
    add_executable(hs2_creation_checks ../../tests/HS2Manager.CppCreationChecks/Checks.cpp)
    target_compile_options(hs2_creation_checks PRIVATE /utf-8 /W4 /EHsc /bigobj)
    target_link_libraries(hs2_creation_checks PRIVATE hs2_creation hs2_card_export)
    add_test(NAME creation_projects COMMAND hs2_creation_checks
                                            "${CMAKE_SOURCE_DIR}/src/HS2Manager.NativeApp/Assets/Brand/hs2-manager.png"
    )
    add_executable(hs2_creation_acceptance ../../tests/HS2Manager.CppCreationChecks/Acceptance.cpp)
    target_compile_options(hs2_creation_acceptance PRIVATE /utf-8 /W4 /EHsc /bigobj)
    target_link_libraries(hs2_creation_acceptance PRIVATE hs2_creation hs2_card_export)
    add_executable(hs2_creation_install_acceptance ../../tests/HS2Manager.CppCreationChecks/InstallationAcceptance.cpp)
    target_compile_options(hs2_creation_install_acceptance PRIVATE /utf-8 /W4 /EHsc /bigobj)
    target_link_libraries(hs2_creation_install_acceptance PRIVATE hs2_creation hs2_card_export)
    add_executable(hs2_creation_tool_runner ../../tests/HS2Manager.CppCreationChecks/OwnedToolRunner.cpp)
    target_compile_options(hs2_creation_tool_runner PRIVATE /utf-8 /W4 /EHsc)
    target_link_libraries(hs2_creation_tool_runner PRIVATE hs2_model_export)
    # Always relink validation executables: Windows tracking may omit transitive
    # static libraries, allowing an acceptance run to exercise an older builder.
    foreach(check hs2_creation_checks hs2_creation_acceptance hs2_creation_install_acceptance)
        target_link_options(
            ${check} PRIVATE "/MANIFEST:EMBED"
            "/MANIFESTINPUT:${CMAKE_SOURCE_DIR}/tests/HS2Manager.CppCoreChecks/LongPaths.manifest"
        )
        set_property(TARGET ${check} PROPERTY VS_GLOBAL_Link_MinimalRebuildFromTracking false)
    endforeach()
endif()
