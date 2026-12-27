# Interface. Tudo, menos o main.cpp, fica numa biblioteca para os testes sem tela.
add_library(resgateapp STATIC
    copyassistant.cpp
    copyassistant.h
    diskcloser.cpp
    diskcloser.h
    helperclient.cpp
    helperclient.h
    logview.cpp
    logview.h
    mainwindow.cpp
    mainwindow.h
    preferences.cpp
    preferences.h
    repairassistant.cpp
    repairassistant.h
    sleepinhibitor.cpp
    stepview.cpp
    stepview.h
    sleepinhibitor.h
    texts.cpp
    texts.h
    unlockdialog.cpp
    unlockdialog.h
    widgets.cpp
    widgets.h
)
target_compile_definitions(resgateapp PUBLIC TRANSLATION_DOMAIN="br-resgate")
target_include_directories(resgateapp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(resgateapp PUBLIC resgatecore Qt6::DBus Qt6::Widgets KF6::ColorScheme KF6::ConfigCore KF6::CoreAddons KF6::I18n)

add_executable(br-resgate main.cpp)
target_link_libraries(br-resgate PRIVATE resgateapp)

install(TARGETS br-resgate RUNTIME DESTINATION bin)
