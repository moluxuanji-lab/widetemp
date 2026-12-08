#ifndef TEST_FDB_CFG_H
#define TEST_FDB_CFG_H
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#define FDB_USING_KVDB
#define FDB_USING_FILE_POSIX_MODE
#define FDB_WRITE_GRAN 1
#define FDB_PRINT(...) ((void)0)
#endif
