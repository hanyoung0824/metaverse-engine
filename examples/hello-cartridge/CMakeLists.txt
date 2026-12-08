# 엔진에 끼우는 가장 작은 카트리지. 접속한 사람끼리 말을 주고받음
# 카트리지(cartridges/hello/), 콘솔 클라이언트(hello_client), 부하 테스트(hello_loadtest)

# 서버와 클라이언트가 함께 쓰는 패킷 정의
add_library(hello_protocol INTERFACE HelloPackets.hpp)
target_include_directories(hello_protocol INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
# 패킷 읽기, 쓰기 코드는 카트리지는 엔진 라이브러리에서, 클라이언트는 realtime-net에서 가져가므로 헤더만 넘김
target_link_libraries(hello_protocol INTERFACE $<COMPILE_ONLY:metaverse::protocol>)

metaverse_add_cartridge(hello_cartridge NAME hello SOURCES HelloCartridge.cpp CONFIG server-config.jsonc)
target_link_libraries(hello_cartridge PRIVATE hello_protocol)

add_subdirectory(client)
add_subdirectory(loadtest)
