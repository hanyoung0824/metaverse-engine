# 예제 카트리지. 엔진만 받아서 빌드하고 띄워 볼 때 씀. 실제 게임은 별도 저장소에 카트리지를 만들어 끼움
#   cmake --preset linux-debug -DMETAVERSE_CARTRIDGE=examples/hello-cartridge
#   METAVERSE_CARTRIDGE=hello build/linux-debug/metaverse_server deploy/dev/server-config.jsonc
metaverse_add_cartridge(hello_cartridge NAME hello SOURCES HelloCartridge.cpp CONFIG cartridge-config.jsonc)
