# Native retirement qualification uses the installed Testing fixture and an explicit adapter.
add_executable(WaterRetirementFixture
	"${CMAKE_CURRENT_LIST_DIR}/WaterRetirementHost.cpp"
	"${CMAKE_CURRENT_LIST_DIR}/WaterRetirementMirror.cpp"
	"${CMAKE_CURRENT_LIST_DIR}/WaterRetirementReview.cpp"
	"${PROJECT_SOURCE_DIR}/Editor/TerraEngine-Editor/Core/ViewportTextureRegistry.cpp"
	"${PROJECT_SOURCE_DIR}/cmake/TerraEngine.Windows.manifest")
target_compile_features(WaterRetirementFixture PRIVATE cxx_std_20)
target_compile_definitions(WaterRetirementFixture PRIVATE NOMINMAX
	TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION=1
	TERRAENGINE_RENDERER_EFFICIENCY_VALIDATION=1)
target_include_directories(WaterRetirementFixture PRIVATE
	"${PROJECT_SOURCE_DIR}"
	"${PROJECT_SOURCE_DIR}/Engine"
	"${PROJECT_SOURCE_DIR}/Editor/TerraEngine-Editor"
	"${PROJECT_SOURCE_DIR}/External/cimgui/imgui")
target_link_libraries(WaterRetirementFixture PRIVATE TerraEngine-Engine cimgui glfw)
install(TARGETS WaterRetirementFixture RUNTIME DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Water")
install(FILES $<TARGET_RUNTIME_DLLS:WaterRetirementFixture>
	DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Water")
