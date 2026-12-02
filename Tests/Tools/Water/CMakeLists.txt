# Keep the authored fixture inputs with the Testing-only evidence runners.
# Exclude generated project output so an install always starts from source inputs.
if(WIN32)
	add_subdirectory(Retirement)
	add_executable(TerraEngine-WaterPhysicsStepChecks
		"${PROJECT_SOURCE_DIR}/Tests/Engine/Water/WaterPhysicsStepTests.cpp")
	target_compile_features(TerraEngine-WaterPhysicsStepChecks PRIVATE cxx_std_20)
	target_link_libraries(TerraEngine-WaterPhysicsStepChecks PRIVATE TerraEngine-Engine)
	add_test(NAME Engine.Water.PhysicsStep COMMAND $<TARGET_FILE:TerraEngine-WaterPhysicsStepChecks>)
	set_tests_properties(Engine.Water.PhysicsStep PROPERTIES LABELS "Engine;Water;Physics"
		ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:TerraEngine-Engine>")

	add_executable(TerraEngine-WaterSourceManagedChecks WaterSourceManagedNativeChecks.cpp)
	target_compile_features(TerraEngine-WaterSourceManagedChecks PRIVATE cxx_std_20)
	target_link_libraries(TerraEngine-WaterSourceManagedChecks PRIVATE TerraEngine-Engine)
	add_test(NAME Engine.Water.SourceManaged COMMAND $<TARGET_FILE:TerraEngine-WaterSourceManagedChecks>)
	set_tests_properties(Engine.Water.SourceManaged PROPERTIES LABELS "Engine;Water;Scene"
		ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:TerraEngine-Engine>")
endif()

install(DIRECTORY "${PROJECT_SOURCE_DIR}/Tests/Fixtures/Water/"
	DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Fixtures/Water"
	PATTERN "bin" EXCLUDE
	PATTERN "obj" EXCLUDE
	PATTERN "Build" EXCLUDE
	PATTERN "Builds" EXCLUDE
	PATTERN "Library" EXCLUDE
	PATTERN "Temp" EXCLUDE
	PATTERN ".gitignore" EXCLUDE)

install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/"
	DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Water"
	FILES_MATCHING
	PATTERN "*.ps1"
	PATTERN "*.psm1"
	PATTERN "*.py"
	PATTERN "OwnedWindow.cs"
	PATTERN "README.md")
