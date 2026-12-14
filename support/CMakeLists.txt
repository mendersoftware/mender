set(SYSTEMD_UNIT_DIR /lib/systemd/system CACHE STRING "Directory where systemd unit files are installed")

include(GNUInstallDirs)

option(MENDER_DATA_DIR_SYSTEMD_UNIT "Install the mender-data-dir.service file" OFF)

set(DBUS_POLICY_FILES
  dbus/io.mender.AuthenticationManager.conf
)
set(DBUS_SERVICE_FILES
  dbus/io.mender.AuthenticationManager.service
)
set(DOCS_EXAMPLES demo.crt)
set(IDENTITYSCRIPTS mender-device-identity)
# Point the script at the installed mender-update, see src/mender-update/CMakeLists.txt
configure_file(mender-inventory-provides.in mender-inventory-provides @ONLY)
# Look for update modules where they are installed, see MODULES below
configure_file(mender-inventory-update-modules.in mender-inventory-update-modules @ONLY)

set(INVENTORYSCRIPTS
  ${CMAKE_CURRENT_BINARY_DIR}/mender-inventory-provides
  mender-inventory-hostinfo
  mender-inventory-intervals
  mender-inventory-network
  ${CMAKE_CURRENT_BINARY_DIR}/mender-inventory-update-modules
)
if(NOT ${CMAKE_SYSTEM_NAME} STREQUAL "QNX")
  list(APPEND INVENTORYSCRIPTS
    mender-inventory-bootloader-integration
    mender-inventory-os
    mender-inventory-rootfs-type
  )
endif()

set(INVENTORY_NETWORKSCRIPTS mender-inventory-geo
)
set (ROOTFS_IMAGE
  modules/rootfs-image
)
set(MODULES
  modules/directory
  modules/single-file
)
if(NOT ${CMAKE_SYSTEM_NAME} STREQUAL "QNX")
  list(APPEND MODULES ${ROOTFS_IMAGE})
endif()
set(MODULES_ARTIFACT_GENERATORS
  modules-artifact-gen/directory-artifact-gen
  modules-artifact-gen/single-file-artifact-gen
)
set(SYSTEMD_UNITS
  mender-updated.service
  mender-authd.service
)

if(MENDER_DATA_DIR_SYSTEMD_UNIT)
  list(APPEND SYSTEMD_UNITS mender-data-dir.service)
endif()

install(PROGRAMS ${INVENTORYSCRIPTS}
  DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/mender/inventory
  COMPONENT inventory-scripts
)
add_custom_target(install-inventory-scripts
  COMMAND ${CMAKE_COMMAND} --install ${CMAKE_BINARY_DIR} --component inventory-scripts
)
add_custom_target(uninstall-inventory-scripts
  COMMAND ${CMAKE_COMMAND} -D CMAKE_INSTALL_component inventory-scripts -P ${CMAKE_BINARY_DIR}/cmake_uninstall.cmake
  WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
)

install(PROGRAMS ${INVENTORY_NETWORKSCRIPTS}
  DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/mender/inventory
  COMPONENT inventory-network-scripts
  # Disabled by default to avoid API throttling.
  EXCLUDE_FROM_ALL
)
add_custom_target(install-inventory-network-scripts
  COMMAND ${CMAKE_COMMAND} --install ${CMAKE_BINARY_DIR} --component inventory-network-scripts
)
add_custom_target(uninstall-inventory-network-scripts
  COMMAND ${CMAKE_COMMAND} -D CMAKE_INSTALL_component inventory-network-scripts -P ${CMAKE_BINARY_DIR}/cmake_uninstall.cmake
  WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
)

install(PROGRAMS ${IDENTITYSCRIPTS}
  DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/mender/identity
  COMPONENT identity-scripts
)
add_custom_target(install-identity-scripts
  COMMAND ${CMAKE_COMMAND} --install ${CMAKE_BINARY_DIR} --component identity-scripts
)
add_custom_target(uninstall-identity-scripts
  COMMAND ${CMAKE_COMMAND} -D CMAKE_INSTALL_component identity-scripts -P ${CMAKE_BINARY_DIR}/cmake_uninstall.cmake
  WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
)

if(MENDER_USE_DBUS)
  install(FILES ${DBUS_POLICY_FILES}
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/dbus-1/system.d
    COMPONENT dbus-policy-files
  )
  add_custom_target(install-dbus-policy-files
    COMMAND ${CMAKE_COMMAND} --install ${CMAKE_BINARY_DIR} --component dbus-policy-files
  )
  add_custom_target(uninstall-dbus-policy-files
    COMMAND ${CMAKE_COMMAND} -D CMAKE_INSTALL_component dbus-policy-files -P ${CMAKE_BINARY_DIR}/cmake_uninstall.cmake
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
  )
  install(FILES ${DBUS_SERVICE_FILES}
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/dbus-1/system-services
    COMPONENT dbus-service-files
  )
  add_custom_target(install-dbus-service-files
    COMMAND ${CMAKE_COMMAND} --install ${CMAKE_BINARY_DIR} --component dbus-service-files
  )
  add_custom_target(uninstall-dbus-service-files
    COMMAND ${CMAKE_COMMAND} -D CMAKE_INSTALL_component dbus-service-files -P ${CMAKE_BINARY_DIR}/cmake_uninstall.cmake
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
  )
endif()

install(PROGRAMS ${MODULES}
  DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/mender/modules/v3
  COMPONENT modules
)
add_custom_target(install-modules
  COMMAND ${CMAKE_COMMAND} --install ${CMAKE_BINARY_DIR} --component modules
)
add_custom_target(uninstall-modules
  COMMAND ${CMAKE_COMMAND} -D CMAKE_INSTALL_component modules -P ${CMAKE_BINARY_DIR}/cmake_uninstall.cmake
  WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
)

install(PROGRAMS ${MODULES_ARTIFACT_GENERATORS}
  DESTINATION bin
  COMPONENT modules-gen
  # Disabled by default since devices don't typically need them.
  EXCLUDE_FROM_ALL
)
add_custom_target(install-modules-gen
  COMMAND ${CMAKE_COMMAND} --install ${CMAKE_BINARY_DIR} --component modules-gen
)
add_custom_target(uninstall-modules-gen
  COMMAND ${CMAKE_COMMAND} -D CMAKE_INSTALL_component modules-gen -P ${CMAKE_BINARY_DIR}/cmake_uninstall.cmake
  WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
)

if(NOT ${CMAKE_SYSTEM_NAME} STREQUAL "QNX")
  install(FILES ${SYSTEMD_UNITS}
    DESTINATION ${SYSTEMD_UNIT_DIR}
    COMPONENT systemd
  )
  add_custom_target(install-systemd
    COMMAND ${CMAKE_COMMAND} --install ${CMAKE_BINARY_DIR} --component systemd
  )
  add_custom_target(uninstall-systemd
    COMMAND ${CMAKE_COMMAND} -D CMAKE_INSTALL_component systemd -P ${CMAKE_BINARY_DIR}/cmake_uninstall.cmake
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
  )
endif()

# Not using CMAKE_INSTALL_DOCDIR as it will default to .../doc/mender/
# Also not using /usr/share/doc as it is frequently masked in minimal Ubuntu images (MEN-9949)
install(FILES ${DOCS_EXAMPLES}
  DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/mender-auth/examples
  COMPONENT examples
)
add_custom_target(install-examples
  COMMAND ${CMAKE_COMMAND} --install ${CMAKE_BINARY_DIR} --component examples
)
add_custom_target(uninstall-examples
  COMMAND ${CMAKE_COMMAND} -D CMAKE_INSTALL_component examples -P ${CMAKE_BINARY_DIR}/cmake_uninstall.cmake
  WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
)

if(NOT ${CMAKE_SYSTEM_NAME} STREQUAL "QNX")
  install(PROGRAMS ${ROOTFS_IMAGE}
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/mender/modules/v3
    COMPONENT rootfs-image-module
  )
  add_custom_target(install-rootfs-image-module
    COMMAND ${CMAKE_COMMAND} --install ${CMAKE_BINARY_DIR} --component rootfs-image-module
  )
  add_custom_target(uninstall-rootfs-image-module
    COMMAND ${CMAKE_COMMAND} -D CMAKE_INSTALL_component rootfs-image-module -P ${CMAKE_BINARY_DIR}/cmake_uninstall.cmake
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
  )
endif()
