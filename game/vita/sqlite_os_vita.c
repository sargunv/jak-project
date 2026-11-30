/*
 * sqlite3's OS layer on the Vita: none. sqlite3 is built with SQLITE_OS_OTHER, so it needs these
 * two, and without a VFS opening a database fails cleanly (only Jak 2 and Jak 3's editor use one).
 */
int sqlite3_os_init(void) {
  return 0;
}
int sqlite3_os_end(void) {
  return 0;
}
