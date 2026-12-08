# hello 서버 부하 테스트. 봇 여럿이 TCP로 붙어 Say를 보내고, 받은 Said의 누락, 순서, 지연을 보고함
find_package(boost_asio CONFIG REQUIRED)
find_package(Threads REQUIRED)

add_executable(hello_loadtest
	main.cpp
	LoadTest.hpp
	LoadTest.cpp
	Bot.hpp
	Bot.cpp
)
target_include_directories(hello_loadtest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(hello_loadtest PRIVATE hello_protocol realtimenet::packet Boost::asio Threads::Threads)
if(WIN32)
	target_compile_definitions(hello_loadtest PRIVATE _WIN32_WINNT=0x0A00)
endif()
if(MSVC)
	target_compile_options(hello_loadtest PRIVATE /utf-8)
endif()

# 부하 테스트용 서버 설정. hello 카트리지 옆에 두고 metaverse_server에 인자로 넘김
add_custom_target(hello_loadtest_config ALL
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
		${CMAKE_CURRENT_SOURCE_DIR}/loadtest-server-config.jsonc ${METAVERSE_OUTPUT_DIR}/cartridges/hello/loadtest-server-config.jsonc
)
add_dependencies(hello_loadtest_config hello_cartridge)
