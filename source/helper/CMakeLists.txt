# Executor com privilégio (specs.md, seção 7.1): só QtCore, sem dependência gráfica.
add_library(resgatehelper STATIC
    bootrepair.cpp
    bootrepair.h
    diskrepair.cpp
    diskrepair.h
    encryptionrepair.cpp
    encryptionrepair.h
    encryptionsetup.cpp
    encryptionsetup.h
    fstabrepair.cpp
    fstabrepair.h
    fstabsetup.cpp
    fstabsetup.h
    hibernationrepair.cpp
    hibernationrepair.h
    packagerepair.cpp
    passwordrepair.cpp
    passwordrepair.h
    report.cpp
    report.h
    packagerepair.h
    repairplan.cpp
    repairplan.h
    repairs.cpp
    repairs.h
    spacerepair.cpp
    spacerepair.h
    spacesetup.cpp
    spacesetup.h
    diagnosis.cpp
    diagnosis.h
    backupset.cpp
    backupset.h
    commandrunner.cpp
    commandrunner.h
    personalfiles.cpp
    personalfiles.h
    repairmount.cpp
    repairmount.h
    secret.cpp
    secret.h
    session.cpp
    session.h
    checks.cpp
    checks.h
    installedsystem.cpp
    installedsystem.h
    job.h
    operations.cpp
    operations.h
    targetroot.cpp
    targetroot.h
    unlockeddisks.cpp
    unlockeddisks.h
    volumes.cpp
    volumes.h
    workspace.cpp
    workspace.h
)
target_include_directories(resgatehelper PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(resgatehelper PUBLIC resgatecore)

add_executable(br-resgate-helper main.cpp)
target_link_libraries(br-resgate-helper PRIVATE resgatehelper)

install(TARGETS br-resgate-helper RUNTIME DESTINATION libexec)
