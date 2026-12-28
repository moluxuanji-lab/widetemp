// SPDX-License-Identifier: GPL-3.0-or-later
/* Exercise the real request handler with loopback UDP and a single-writer
 * fake file. No disk or controller is involved. */
#undef NDEBUG
#include <assert.h>
#include <arpa/inet.h>
#include <unistd.h>
#define rt_strdup strdup
#define rt_memcpy memcpy
#define rt_memset memset
#define rt_sprintf sprintf
#define closesocket close
#include "tftp_xfer.c"
#include "tftp_server.c"

static int opens, closes;
void *tftp_file_open(const char *name, const char *mode, int write)
{
    assert(write && !strcmp(mode, "octet"));
    return ++opens == 1 ? &opens : NULL;
}
void tftp_file_close(void *fd) { assert(fd == &opens); ++closes; }
int tftp_file_write(void *fd, int pos, void *buf, int len) { return len; }
int tftp_file_read(void *fd, int pos, void *buf, int len) { abort(); }

static struct sockaddr_in address(int sock)
{
    struct sockaddr_in addr;
    socklen_t size = sizeof(addr);
    assert(getsockname(sock, (struct sockaddr *)&addr, &size) == 0);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return addr;
}

static int request(struct tftp_server *server, int sock, const char *path, int expected)
{
    struct tftp_server_private *state = server->_private;
    struct sockaddr_in peer = address(state->server_xfer->sock);
    char buf[128];
    int len = snprintf(buf, sizeof(buf), "%c%c%s%coctet%c", 0, 2, path, 0, 0);
    assert(sendto(sock, buf, len, 0, (struct sockaddr *)&peer, sizeof(peer)) == len);
    struct tftp_packet packet;
    struct tftp_client_xfer *client = tftp_server_request_handle(server, &packet);
    if (client)
        tftp_server_transf_handle(server, client, TFTP_SERVER_EVENT_CONNECT, &packet);
    socklen_t size = sizeof(peer);
    int n = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&peer, &size);
    assert(n >= 4 && buf[0] == 0 && buf[1] == expected);
    if (expected == TFTP_CMD_ACK)
        assert(n == 4 && !buf[2] && !buf[3]);
    return peer.sin_port;
}

int main(void)
{
    alarm(8);
    struct tftp_server *server = tftp_server_create("/", 0);
    assert(server);
    tftp_server_write_set(server, 1);
    struct tftp_server_private *state = server->_private;
    state->server_xfer = tftp_xfer_create("127.0.0.1", 0);
    assert(tftp_xfer_type_set(state->server_xfer, TFTP_XFER_TYPE_SERVER) == TFTP_OK);
    int a = socket(AF_INET, SOCK_DGRAM, 0), b = socket(AF_INET, SOCK_DGRAM, 0);
    const char *path = "download/test.rbl";
    int port = request(server, a, path, TFTP_CMD_ACK);
    assert(request(server, a, path, TFTP_CMD_ACK) == port);
    assert(opens == 1 && closes == 0);
    request(server, b, path, TFTP_CMD_ERROR);
    request(server, a, "download/other.rbl", TFTP_CMD_ERROR);
    assert(opens == 3 && closes == 0);
    struct tftp_client_xfer *active = &state->client_table[0];
    assert(active->pos == 0 && active->retry == TFTP_MAX_RETRY - 1);
    tftp_client_xfer_destroy(server, active);
    assert(closes == 1);
    close(a);
    close(b);
    tftp_xfer_destroy(state->server_xfer);
    free(state->client_table);
    free(server->root_name);
    free(server);
    return 0;
}
