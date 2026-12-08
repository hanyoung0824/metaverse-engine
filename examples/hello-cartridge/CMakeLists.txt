# 엔진에 끼우는 가장 작은 카트리지. 접속한 사람끼리 말을 주고받음
# 서버(hello_server), 콘솔 클라이언트(hello_client), 부하 테스트(hello_loadtest)

# 서버와 클라이언트가 함께 쓰는 패킷 정의
add_library(hello_protocol INTERFACE HelloPackets.hpp)
target_include_directories(hello_protocol INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(hello_protocol INTERFACE metaverse::protocol)

add_library(hello_cartridge STATIC HelloCartridge.cpp)
target_link_libraries(hello_cartridge PUBLIC metaverse::server hello_protocol)
if(MSVC)
	target_compile_options(hello_cartridge PRIVATE /utf-8)
endif()

metaverse_add_server(hello_server CARTRIDGE hello_cartridge CONFIG server-config.jsonc)

add_subdirectory(client)
add_subdirectory(loadtest)
