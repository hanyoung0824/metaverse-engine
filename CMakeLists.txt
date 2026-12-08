cmake_minimum_required(VERSION 3.25)
project(metaverse_engine LANGUAGES CXX)

# 층 구조: realtime-net(연결, 세션) ← server(사용자, 공간, 엔티티) ← 카트리지(게임 콘텐츠)
# 엔진이 main()을 갖고, 콘텐츠는 카트리지 폴더로 끼움: cmake --preset linux-debug -DMETAVERSE_CARTRIDGE=../marmalade-street
# 카트리지 폴더의 CMakeLists.txt는 라이브러리를 만들고 metaverse_add_server(<서버> CARTRIDGE <라이브러리>)를 부름
# 카트리지는 metaverse::server, 패킷 정의만 필요한 쪽은 metaverse::protocol을 링크
add_subdirectory(external/realtime-net)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/MetaverseServer.cmake)

option(METAVERSE_ENGINE_BUILD_EXAMPLES "Build the example cartridge server" ${PROJECT_IS_TOP_LEVEL})
option(METAVERSE_ENGINE_BUILD_TESTS "Build engine unit tests" ${PROJECT_IS_TOP_LEVEL})

if(METAVERSE_ENGINE_BUILD_TESTS)
	enable_testing()
endif()

add_subdirectory(protocol)
add_subdirectory(server)

if(METAVERSE_ENGINE_BUILD_EXAMPLES)
	add_subdirectory(examples/hello-cartridge)
endif()

# 끼울 카트리지 폴더. 상대 경로는 이 저장소 기준. 비우면 카트리지 없이 엔진과 예제만 빌드함
set(METAVERSE_CARTRIDGE "" CACHE PATH "Cartridge folder to build a server with (e.g. ../marmalade-street)")

if(METAVERSE_CARTRIDGE)
	cmake_path(ABSOLUTE_PATH METAVERSE_CARTRIDGE BASE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} NORMALIZE
		OUTPUT_VARIABLE cartridge_dir)

	if(NOT EXISTS ${cartridge_dir}/CMakeLists.txt)
		message(FATAL_ERROR "METAVERSE_CARTRIDGE: no CMakeLists.txt in ${cartridge_dir}")
	endif()

	message(STATUS "Cartridge: ${cartridge_dir}")
	add_subdirectory(${cartridge_dir} ${CMAKE_CURRENT_BINARY_DIR}/cartridge)
endif()
