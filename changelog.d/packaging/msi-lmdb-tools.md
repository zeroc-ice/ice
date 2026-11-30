- Fixed the LMDB command line tools installed by the Windows installer (`mdb_copy`, `mdb_dump`, `mdb_load` and
  `mdb_stat`), which failed to start unless MSYS2 was installed because they required `msys-2.0.dll`. The installer now
  ships the LMDB 0.9.36 tools, which only depend on system DLLs.
