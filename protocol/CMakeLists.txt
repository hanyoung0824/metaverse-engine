set(INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/include/metaverse/protocol)

# 서버와 클라이언트가 함께 쓰는 엔진 패킷 정의. 헤더만 있음
add_library(metaverse_protocol INTERFACE
	${INCLUDE_DIR}/EngineProtocol.hpp
	${INCLUDE_DIR}/EnginePackets.hpp
	${INCLUDE_DIR}/WorldPackets.hpp
)
add_library(metaverse::protocol ALIAS metaverse_protocol)
target_include_directories(metaverse_protocol INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(metaverse_protocol INTERFACE realtimenet::packet)

if(METAVERSE_ENGINE_BUILD_TESTS)
	add_subdirectory(tests)
endif()
