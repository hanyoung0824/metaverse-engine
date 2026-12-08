set(INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/include/metaverse/server)
set(SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_library(metaverse_server STATIC
	${INCLUDE_DIR}/Cartridge.hpp
	${INCLUDE_DIR}/Database.hpp
	${INCLUDE_DIR}/EngineServer.hpp
	${INCLUDE_DIR}/User.hpp
	${INCLUDE_DIR}/UserManager.hpp
	${SOURCE_DIR}/Database.cpp
	${SOURCE_DIR}/EngineServer.cpp
	${SOURCE_DIR}/User.cpp
	${SOURCE_DIR}/UserManager.cpp
)
add_library(metaverse::server ALIAS metaverse_server)
target_include_directories(metaverse_server
	PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
	PRIVATE ${SOURCE_DIR}
)
target_compile_features(metaverse_server PUBLIC cxx_std_20)
if(MSVC)
	target_compile_options(metaverse_server PRIVATE /utf-8)
endif()
find_package(libpqxx CONFIG REQUIRED)
target_link_libraries(metaverse_server PUBLIC realtimenet::server metaverse::protocol libpqxx::pqxx)

# 서버 실행 파일의 main(). 카트리지의 createCartridge()를 불러 서버에 끼움. metaverse_add_server()가 링크함
add_library(metaverse_server_main OBJECT ${SOURCE_DIR}/ServerMain.cpp)
add_library(metaverse::server_main ALIAS metaverse_server_main)
target_link_libraries(metaverse_server_main PUBLIC metaverse::server)
if(MSVC)
	target_compile_options(metaverse_server_main PRIVATE /utf-8)
endif()

if(METAVERSE_ENGINE_BUILD_TESTS)
	add_subdirectory(tests)
endif()
