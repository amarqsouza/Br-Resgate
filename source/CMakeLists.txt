cmake_minimum_required(VERSION 3.31)

project(br-resgate VERSION 1.1.1 LANGUAGES CXX)

# Versões mínimas: as do Br OS 13 (Debian 13), o alvo mais antigo (specs.md, seção 2.1).
set(QT_MIN_VERSION "6.8.2")
set(KF_MIN_VERSION "6.13.0")

find_package(ECM ${KF_MIN_VERSION} REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(ECMAddTests)
include(FeatureSummary)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Core DBus Widgets Test)
find_package(KF6 ${KF_MIN_VERSION} REQUIRED COMPONENTS ColorScheme Config CoreAddons I18n)

add_compile_definitions(BR_RESGATE_VERSION="${PROJECT_VERSION}")

add_subdirectory(core)
add_subdirectory(helper)
add_subdirectory(app)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

install(FILES data/com.br_os.resgate.desktop DESTINATION share/applications)
install(FILES data/com.br_os.resgate.policy DESTINATION share/polkit-1/actions)
install(FILES data/icons/com.br_os.resgate.svg DESTINATION share/icons/hicolor/scalable/apps)
foreach(size 16 22 24)
    install(FILES data/icons/com.br_os.resgate-small.svg
        DESTINATION share/icons/hicolor/${size}x${size}/apps
        RENAME com.br_os.resgate.svg)
endforeach()
# O deploy.sh põe em /etc/xdg/autostart: cria o atalho na área de trabalho da live.
install(FILES data/com.br_os.resgate.shortcut.desktop DESTINATION share/xdg/autostart)
install(PROGRAMS data/br-resgate-live-shortcut DESTINATION libexec)
# Passo do Calamares que remove o programa do sistema recém-instalado.
install(FILES data/shellprocess_resgate.conf DESTINATION share/calamares/modules)

feature_summary(WHAT ALL INCLUDE_QUIET_PACKAGES FATAL_ON_MISSING_REQUIRED_PACKAGES)
