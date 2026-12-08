add_executable(metaverse_server_tests UserManagerTests.cpp)
target_link_libraries(metaverse_server_tests PRIVATE metaverse::server)
if(MSVC)
	target_compile_options(metaverse_server_tests PRIVATE /utf-8)
endif()
add_test(NAME metaverse_server_tests COMMAND metaverse_server_tests)

find_package(OpenSSL REQUIRED)

# 엔진 내부(src/)를 직접 시험함. 엔진 라이브러리는 모든 심볼을 내보냄
add_executable(metaverse_google_id_token_tests GoogleIdTokenTests.cpp TestJwt.hpp)
target_include_directories(metaverse_google_id_token_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(metaverse_google_id_token_tests PRIVATE metaverse::server OpenSSL::Crypto)
add_test(NAME metaverse_google_id_token_tests COMMAND metaverse_google_id_token_tests)

# METAVERSE_TEST_DATABASE_URL이 없으면 건너뜀
add_executable(metaverse_engine_server_tests EngineServerTests.cpp)
target_include_directories(metaverse_engine_server_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(metaverse_engine_server_tests PRIVATE metaverse::server realtimenet::client)
if(MSVC)
	target_compile_options(metaverse_engine_server_tests PRIVATE /utf-8)
endif()
add_test(NAME metaverse_engine_server_tests COMMAND metaverse_engine_server_tests)
set_tests_properties(metaverse_engine_server_tests PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

# METAVERSE_TEST_DATABASE_URL이 없으면 건너뜀
add_executable(metaverse_database_tests DatabaseTests.cpp)
target_link_libraries(metaverse_database_tests PRIVATE metaverse::server)
if(MSVC)
	target_compile_options(metaverse_database_tests PRIVATE /utf-8)
endif()
add_test(NAME metaverse_database_tests COMMAND metaverse_database_tests)
set_tests_properties(metaverse_database_tests PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
