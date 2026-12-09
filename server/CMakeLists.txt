set(INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/include/metaverse/server)
set(SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)

# 엔진 라이브러리. 서버 실행 파일과 실행 중에 불러오는 카트리지가 함께 쓰도록 공유 라이브러리로 만듦
add_library(metaverse_engine SHARED
	${INCLUDE_DIR}/Cartridge.hpp
	${INCLUDE_DIR}/Database.hpp
	${INCLUDE_DIR}/EngineServer.hpp
	${INCLUDE_DIR}/User.hpp
	${INCLUDE_DIR}/UserManager.hpp
	${SOURCE_DIR}/Accounts.hpp
	${SOURCE_DIR}/Accounts.cpp
	${SOURCE_DIR}/Database.cpp
	${SOURCE_DIR}/EngineServer.cpp
	${SOURCE_DIR}/User.cpp
	${SOURCE_DIR}/UserManager.cpp
)
add_library(metaverse::server ALIAS metaverse_engine)
target_include_directories(metaverse_engine
	PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
	PRIVATE ${SOURCE_DIR}
)
target_compile_features(metaverse_engine PUBLIC cxx_std_20)
if(MSVC)
	target_compile_options(metaverse_engine PRIVATE /utf-8)
endif()
find_package(libpqxx CONFIG REQUIRED)

# realtime-net과 libpqxx는 정적 라이브러리를 통째로 엔진에 넣음. 엔진이 안 쓰는 함수도 카트리지가 부를 수 있기 때문
# 링크하는 쪽(카트리지, 테스트)에는 헤더만 넘기고 정적 라이브러리는 넘기지 않음. 넘기면 상태(로거 등)가 둘로 갈림
set(ENGINE_STATIC_LIBRARIES
	realtimenet::server realtimenet::network realtimenet::packet realtimenet::utility libpqxx::pqxx
)
foreach(library IN LISTS ENGINE_STATIC_LIBRARIES)
	target_link_libraries(metaverse_engine
		PUBLIC $<COMPILE_ONLY:${library}>
		PRIVATE $<LINK_LIBRARY:WHOLE_ARCHIVE,${library}>
	)
endforeach()
target_link_libraries(metaverse_engine PUBLIC $<COMPILE_ONLY:metaverse::protocol>)
# 입장권 해시(SHA-256)에 씀
find_package(OpenSSL REQUIRED)
target_link_libraries(metaverse_engine PRIVATE OpenSSL::SSL OpenSSL::Crypto)
set_target_properties(metaverse_engine PROPERTIES
	OUTPUT_NAME metaverse_engine
	RUNTIME_OUTPUT_DIRECTORY ${METAVERSE_OUTPUT_DIR}
	LIBRARY_OUTPUT_DIRECTORY ${METAVERSE_OUTPUT_DIR}
	WINDOWS_EXPORT_ALL_SYMBOLS ON
)

# 서버 실행 파일. 설정 파일의 "cartridge"를 보고 카트리지를 불러와 엔진에 끼움
add_executable(metaverse_server
	${SOURCE_DIR}/CartridgeLibrary.hpp
	${SOURCE_DIR}/CartridgeLibrary.cpp
	${SOURCE_DIR}/ServerMain.cpp
)
target_link_libraries(metaverse_server PRIVATE metaverse::server ${CMAKE_DL_LIBS})
set_target_properties(metaverse_server PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${METAVERSE_OUTPUT_DIR})
if(MSVC)
	target_compile_options(metaverse_server PRIVATE /utf-8)
endif()
# 개발용 엔진 설정을 실행 파일 옆에 둠
add_custom_command(TARGET metaverse_server POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/server-config.jsonc $<TARGET_FILE_DIR:metaverse_server>/server-config.jsonc
)

if(METAVERSE_ENGINE_BUILD_TESTS)
	add_subdirectory(tests)
endif()
