#include "RyanW5500Store.h"

wiz_NetInfo gWIZNETINFO = {.mac = {0x00, 0x08, 0xdc, 0x00, 0xab, 0xcd},
                           .ip = {192, 168, 62, 17},
                           .sn = {255, 255, 248, 0},
                           .gw = {192, 168, 60, 1},
                           .dns = {114, 114, 114, 114},
                           .dhcp = NETINFO_STATIC};

RyanW5500Entry_t RyanW5500Entry = {0};
