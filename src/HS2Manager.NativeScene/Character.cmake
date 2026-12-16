add_library(
    hs2_character STATIC
    "${CMAKE_CURRENT_LIST_DIR}/Character/CharacterCatalog.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/CharacterBodyCatalog.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/CharacterShaders.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Environment/EnvironmentReader.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Scene/SceneXml.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/CharacterExtensions.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/CharacterPushUp.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Assets/MonoSchema.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/CharacterPreparation.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/CharacterFraming.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentEffects.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentCharacter.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentAppearance.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentTexture.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentCloth.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentOcclusion.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentPattern.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentGlow.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentWearable.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentFitting.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentHair.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentDynamics.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentLocks.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentHands.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentCostume.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentSilhouette.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentBottom.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentSole.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentOrnament.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Character/IndependentDress.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/Tools/MakerImport.cpp"
)
target_compile_features(hs2_character PUBLIC cxx_std_20)
target_include_directories(hs2_character PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
target_compile_options(hs2_character PRIVATE /utf-8 /W4 /EHsc /fp:precise)
target_link_libraries(hs2_character PUBLIC hs2_scene hs2_core hs2_archive hs2_core_components windowscodecs ole32)
add_executable(HS2MakerImport "${CMAKE_CURRENT_LIST_DIR}/Tools/MakerImportMain.cpp")
target_compile_options(HS2MakerImport PRIVATE /utf-8 /W4 /EHsc)
target_link_libraries(HS2MakerImport PRIVATE hs2_character)
if(BUILD_TESTING)
    add_executable(
        hs2_catalog_checks "${CMAKE_CURRENT_LIST_DIR}/../../tests/HS2Manager.CppSceneChecks/CatalogChecks.cpp"
    )
    target_compile_options(hs2_catalog_checks PRIVATE /utf-8 /W4 /EHsc)
    target_link_libraries(hs2_catalog_checks PRIVATE hs2_character)
    add_test(NAME character_catalog COMMAND hs2_catalog_checks "${CMAKE_CURRENT_LIST_DIR}/Resources/classdata.tpk")
    set_tests_properties(character_catalog PROPERTIES TIMEOUT 60)
    add_executable(
        hs2_character_checks "${CMAKE_CURRENT_LIST_DIR}/../../tests/HS2Manager.CppSceneChecks/CharacterChecks.cpp"
    )
    target_compile_options(hs2_character_checks PRIVATE /utf-8 /W4 /EHsc)
    target_link_libraries(hs2_character_checks PRIVATE hs2_character)
    add_executable(
        hs2_extension_checks "${CMAKE_CURRENT_LIST_DIR}/../../tests/HS2Manager.CppSceneChecks/ExtensionChecks.cpp"
    )
    target_compile_options(hs2_extension_checks PRIVATE /utf-8 /W4 /EHsc)
    target_link_libraries(hs2_extension_checks PRIVATE hs2_character)
    add_test(NAME cpp_extensions COMMAND hs2_extension_checks)
    add_executable(
        hs2_mono_schema_checks "${CMAKE_CURRENT_LIST_DIR}/../../tests/HS2Manager.CppSceneChecks/MonoSchemaChecks.cpp"
    )
    target_compile_options(hs2_mono_schema_checks PRIVATE /utf-8 /W4 /EHsc)
    target_link_libraries(hs2_mono_schema_checks PRIVATE hs2_character)
    add_executable(
        hs2_environment_checks "${CMAKE_CURRENT_LIST_DIR}/../../tests/HS2Manager.CppSceneChecks/EnvironmentChecks.cpp"
    )
    target_compile_options(hs2_environment_checks PRIVATE /utf-8 /W4 /EHsc)
    target_link_libraries(hs2_environment_checks PRIVATE hs2_character)
    add_executable(
        hs2_runtime_checks "${CMAKE_CURRENT_LIST_DIR}/../../tests/HS2Manager.CppSceneChecks/RuntimeChecks.cpp"
                           "${CMAKE_CURRENT_LIST_DIR}/../../tests/HS2Manager.CppRenderingChecks/FrozenDefinition.cpp"
    )
    target_compile_options(hs2_runtime_checks PRIVATE /utf-8 /W4 /EHsc)
    target_link_libraries(hs2_runtime_checks PRIVATE hs2_character)
endif()
