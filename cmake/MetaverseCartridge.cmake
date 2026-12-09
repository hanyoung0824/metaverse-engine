# metaverse_add_cartridge(<타깃> NAME <이름> SOURCES <소스>... [CONFIG <cartridge-config.jsonc>])
# 카트리지 공유 라이브러리를 만들어 실행 파일 옆의 cartridges/<이름>/<이름>.so(.dll)에 둠
# 서버는 엔진 설정의 "cartridge": "<이름>"(또는 환경 변수 METAVERSE_CARTRIDGE)을 보고 이 파일을 불러옴
# 소스 하나에 METAVERSE_CARTRIDGE(클래스)가 있어야 함
# CONFIG는 카트리지 설정(게임 DB 같은 콘텐츠 설정). 빌드할 때마다 cartridges/<이름>/cartridge-config.jsonc로 복사함
#   실행: METAVERSE_CARTRIDGE=<이름> metaverse_server <엔진 설정>   (개발은 deploy/dev/start.sh)
# 만든 뒤 target_link_libraries(), target_include_directories()로 더 붙여도 됨
function(metaverse_add_cartridge target)
	cmake_parse_arguments(PARSE_ARGV 1 ARG "" "NAME;CONFIG" "SOURCES")

	if(NOT ARG_NAME MATCHES "^[A-Za-z0-9_-]+$")
		message(FATAL_ERROR "metaverse_add_cartridge(${target}): NAME must be letters, digits, - or _")
	endif()

	if(NOT ARG_SOURCES)
		message(FATAL_ERROR "metaverse_add_cartridge(${target}): SOURCES is required")
	endif()

	set(output_dir ${METAVERSE_OUTPUT_DIR}/cartridges/${ARG_NAME})

	add_library(${target} MODULE ${ARG_SOURCES})
	target_link_libraries(${target} PRIVATE metaverse::server)
	set_target_properties(${target} PROPERTIES
		OUTPUT_NAME ${ARG_NAME}
		PREFIX ""
		LIBRARY_OUTPUT_DIRECTORY ${output_dir}
		RUNTIME_OUTPUT_DIRECTORY ${output_dir}
	)
	if(MSVC)
		target_compile_options(${target} PRIVATE /utf-8)
	endif()

	# 서버 실행 파일과 함께 빌드되도록 묶음
	add_dependencies(${target} metaverse_server)

	if(ARG_CONFIG)
		cmake_path(ABSOLUTE_PATH ARG_CONFIG BASE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} NORMALIZE)
		add_custom_target(${target}_config ALL
			COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ARG_CONFIG} ${output_dir}/cartridge-config.jsonc
		)
		add_dependencies(${target}_config ${target})
	endif()
endfunction()
