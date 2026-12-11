add_executable(metaverse_protocol_tests EngineProtocolTests.cpp)
target_link_libraries(metaverse_protocol_tests PRIVATE metaverse::protocol)
if(MSVC)
	target_compile_options(metaverse_protocol_tests PRIVATE /utf-8)
endif()
add_test(NAME metaverse_protocol_tests COMMAND metaverse_protocol_tests)

# 골든 바이트 (vectors/engine-packets.json). TS 쪽 테스트도 같은 파일을 읽음
find_package(nlohmann_json CONFIG REQUIRED)
add_executable(metaverse_protocol_golden_tests GoldenTests.cpp)
target_link_libraries(metaverse_protocol_golden_tests PRIVATE metaverse::protocol nlohmann_json::nlohmann_json)
target_compile_definitions(metaverse_protocol_golden_tests PRIVATE
	METAVERSE_PROTOCOL_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/../vectors/engine-packets.json")
if(MSVC)
	target_compile_options(metaverse_protocol_golden_tests PRIVATE /utf-8)
endif()
add_test(NAME metaverse_protocol_golden_tests COMMAND metaverse_protocol_golden_tests)
