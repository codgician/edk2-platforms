# SPDX-License-Identifier: BSD-2-Clause-Patent
sky1_host_executable(ftpmdxe_test SOURCES FtpmDxeTest.c)
foreach(CASE transport bad-size tpm-error exiting no-session abandoned ree-fs)
  add_test(NAME ftpmdxe_${CASE} COMMAND ftpmdxe_test ${CASE})
endforeach()
