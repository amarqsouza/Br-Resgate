# Parsers e lógica pura, compartilhados pela interface e pelo helper. Só QtCore.
add_library(resgatecore STATIC
    blockdevices.cpp
    bootfiles.cpp
    bootfiles.h
    blockdevices.h
    encryption.cpp
    encryption.h
    filecopy.cpp
    filecopy.h
    livesystem.cpp
    livesystem.h
    packages.cpp
    packages.h
    protocol.cpp
    protocol.h
    smart.cpp
    smart.h
    systemfiles.cpp
    systemfiles.h
)
target_include_directories(resgatecore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(resgatecore PUBLIC Qt6::Core)
