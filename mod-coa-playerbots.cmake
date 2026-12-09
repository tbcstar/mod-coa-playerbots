# Included by modules/CMakeLists.txt after the module sources have been collected.
#
# Ships the module's config template as <install>/configs/modules/mod_coa_playerbots.conf.dist
# (CopyModuleConfig is defined in src/cmake/macros/ConfigInstall.cmake and is what every AC
# module uses for its .conf.dist). The module itself needs no extra targets: its sources live
# in src/, and the core's module discovery collects every file below that directory into the
# shared `modules` static library.

CopyModuleConfig("${CMAKE_SOURCE_DIR}/modules/mod-coa-playerbots/conf/mod_coa_playerbots.conf.dist")
