# 로그인 서버 metaverse_login. 계정 DB 작업과 구글 ID 토큰 검증은 엔진 라이브러리(server/src)의 것을 그대로 씀
set(SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_library(metaverse_login_core STATIC
	${SOURCE_DIR}/LoginServer.hpp
	${SOURCE_DIR}/LoginServer.cpp
)
target_include_directories(metaverse_login_core
	PUBLIC ${SOURCE_DIR}
	PRIVATE ${PROJECT_SOURCE_DIR}/server/src
)
target_link_libraries(metaverse_login_core PUBLIC metaverse::server $<COMPILE_ONLY:metaverse::protocol>)
if(MSVC)
	target_compile_options(metaverse_login_core PRIVATE /utf-8)
endif()

add_executable(metaverse_login ${SOURCE_DIR}/LoginMain.cpp)
# 로그 시스템(Logger)은 realtime-net 내부 헤더. 구현은 엔진 라이브러리 안에 있음
target_link_libraries(metaverse_login PRIVATE metaverse_login_core $<COMPILE_ONLY:realtime_net_utility_internal>)
set_target_properties(metaverse_login PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${METAVERSE_OUTPUT_DIR})
if(MSVC)
	target_compile_options(metaverse_login PRIVATE /utf-8)
endif()

# 실행 파일 옆에 개발용 설정을 둠
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/login-config.jsonc ${METAVERSE_OUTPUT_DIR}/login-config.jsonc COPYONLY)

if(METAVERSE_ENGINE_BUILD_TESTS)
	add_subdirectory(tests)
endif()
