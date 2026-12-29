/*
STEAM_CM_HANDSHAKE.C

An offline server on a socket pair for tools/test_steam_client.py: the
WebSocket a session runs over (its opening, frames whole, split and
fragmented, pings, and what is refused), and messages of one connection
kept out of the next. The TLS under it is a stand-in that passes the bytes
through (posix_tls.c's own is Mbed TLS's to test).
*/

#include "../../port/linux/src/steam_cm.c"
#include "../../port/linux/src/update.h"

#include <poll.h>
#include <stdio.h>
#include <signal.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>

void platform_log(const char *format, ...) { (void)format; }
unsigned long system_milliseconds(void) { return 0; }
#if defined(HALO_ANDROID)
/* (Android's steam_net.c fetches through the app's host) */
struct host_https_sizes;
int host_https_get(const char *url, char *headers, char *body, char *error, struct host_https_sizes *sizes);
int host_https_get(const char *url, char *headers, char *body, char *error, struct host_https_sizes *sizes)
{
	(void)url; (void)headers; (void)body; (void)sizes;
	snprintf(error, 64, "offline");
	return 0;
}
#endif
int update_https_request(const char *method, const char *url, const char *headers, const void *body,
	unsigned long body_size, unsigned long maximum, struct update_response *response, char *error, int error_size)
{
	(void)method; (void)url; (void)headers; (void)body; (void)body_size; (void)maximum; (void)response;
	snprintf(error, (size_t)error_size, "offline");
	return 0;
}
int posix_socket(int family, int type, int protocol) { (void)family; (void)type; (void)protocol; return -1; }
int posix_socket_close(int s) { return close(s); }
int posix_socket_connect(int s, const void *address, int length) { (void)s; (void)address; (void)length; return -1; }
int posix_socket_send(int s, const void *buffer, int length, int flags)
{
	(void)flags;
	return (int)send(s, buffer, (size_t)length, 0);
}
int posix_socket_recv(int s, void *buffer, int length, int flags)
{
	(void)flags;
	return (int)recv(s, buffer, (size_t)length, 0);
}
int posix_socket_set_nonblocking(int s, int on) { (void)s; (void)on; return 0; }
int posix_socket_set_nodelay(int s) { (void)s; return 0; }
int posix_socket_getsockopt(int s, int level, int name, void *value, int *length)
{
	(void)s; (void)level; (void)name; (void)value; (void)length;
	return -1;
}
int posix_socket_last_error(void) { return 0; }
int posix_socket_select(int *read, int *read_count, int *write, int *write_count, int *error, int *error_count,
	posix_long seconds, posix_long microseconds, int infinite)
{
	struct pollfd entry = { write ? write[0] : read[0], (short)(write ? POLLOUT : POLLIN), 0 };
	int ready = poll(&entry, 1, infinite ? -1 : (int)(seconds * 1000 + microseconds / 1000));

	(void)error;
	(void)error_count;
	if (ready < 0 || (entry.revents & POLLNVAL))
		return -1;
	if (write)
		*write_count = ready;
	else
		*read_count = ready;
	return ready;
}
posix_ulong posix_resolve_ipv4(const char *host) { (void)host; return 0; }
void posix_random_bytes(void *buffer, posix_ulong size)
{
	/* (getentropy, on Linux and macOS alike: 256 bytes at a time) */
	unsigned char *bytes = buffer;

	while (size)
	{
		size_t part = size > 256 ? 256 : (size_t)size;

		if (getentropy(bytes, part) != 0)
			abort();
		bytes += part;
		size -= part;
	}
}

static int failed;

static void check(int ok, char const *what)
{
	if (!ok)
	{
		fprintf(stderr, "FAILED: %s\n", what);
		failed = 1;
	}
}

/* ---------- TLS's stand-in: the bytes as they are */

static struct { unsigned char bytes[1 << 20]; int size; } in, out;

static int take(void *from, int *have, void *buffer, int size)
{
	int count = *have < size ? *have : size;

	memcpy(buffer, from, (size_t)count);
	memmove(from, (char *)from + count, (size_t)(*have - count));
	*have -= count;
	return count;
}

int posix_tls_open(const char *host) { (void)host; in.size = out.size = 0; return 0; }
void posix_tls_close(int handle) { (void)handle; }
int posix_tls_input(int handle, const void *data, int size)
{
	(void)handle;
	memcpy(in.bytes + in.size, data, (size_t)size);
	in.size += size;
	return 1;
}
int posix_tls_output(int handle, void *buffer, int size) { (void)handle; return take(out.bytes, &out.size, buffer, size); }
int posix_tls_handshake(int handle, char *error, int error_size) { (void)handle; (void)error; (void)error_size; return 1; }
int posix_tls_receive(int handle, void *buffer, int size) { (void)handle; return take(in.bytes, &in.size, buffer, size); }
int posix_tls_send(int handle, const void *data, int size)
{
	(void)handle;
	memcpy(out.bytes + out.size, data, (size_t)size);
	out.size += size;
	return 1;
}

/* ---------- the server */

static void put(int s, void const *data, size_t size)
{
	if (send(s, data, size, 0) != (ssize_t)size)
		abort();
}

/* a frame from the server (not masked) */
static void frame(int s, int first, void const *data, size_t size)
{
	unsigned char head[4] = { (unsigned char)first, (unsigned char)size };

	if (size >= 126)
	{
		head[1] = 126;
		head[2] = (unsigned char)(size >> 8);
		head[3] = (unsigned char)size;
	}
	put(s, head, size >= 126 ? 4 : 2);
	put(s, data, size);
}

/* a client's frame read and unmasked: its size, its first byte in *first */
static size_t client_frame(int s, int *first, unsigned char *data)
{
	unsigned char head[8];
	size_t size, i;

	if (recv(s, head, 2, MSG_WAITALL) != 2)
		abort();
	check((head[1] & 0x80) != 0, "a client's frame is masked");
	*first = head[0];
	size = head[1] & 127;
	if (size == 126)
	{
		if (recv(s, head, 2, MSG_WAITALL) != 2)
			abort();
		size = (size_t)head[0] << 8 | head[1];
	}
	if (recv(s, head, 4, MSG_WAITALL) != 4 || (size && recv(s, data, size, MSG_WAITALL) != (ssize_t)size))
		abort();
	for (i = 0; i < size; i++)
		data[i] ^= head[i & 3];
	return size;
}

/* the server's end of a connection whose WebSocket gets answer: the client's result in *opened */
static int connection(struct steam_cm *cm, char const *answer, int *opened)
{
	int pair[2];

	if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0)
		abort();
	cm->socket = pair[0];
	put(pair[1], answer, strlen(answer));
	*opened = cm_websocket_open(cm, "steam.example", "steam.example:443");
	cm->connected = *opened;
	return pair[1];
}

/* a Multi holding one logon answer */
static size_t multi_message(unsigned char *bytes)
{
	/* (the inner message: EMsg with the protocol buffer bit, an empty header, eresult 5) */
	unsigned char inner[4 + 8 + 2];

	write32(inner, 10);
	write32(inner + 4, EMSG_CLIENT_LOGON_RESPONSE | PROTO_MASK);
	write32(inner + 8, 0);
	inner[12] = 0x08;
	inner[13] = 5;
	write32(bytes, EMSG_MULTI | PROTO_MASK);
	write32(bytes + 4, 0);
	bytes[8] = 0x12;
	bytes[9] = sizeof(inner);
	memcpy(bytes + 10, inner, sizeof(inner));
	return 10 + sizeof(inner);
}

#define SWITCHING "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n\r\n"

int main(void)
{
	struct steam_cm *cm = calloc(1, sizeof(*cm));
	static unsigned char large[5000], got[8192];
	unsigned char multi[64], *copy, *data;
	size_t size = multi_message(multi), data_size, i;
	int server, opened, first;
	char request[1024] = "";

	/* (a closed server end's send must fail, not kill the test) */
	signal(SIGPIPE, SIG_IGN);
	cm->socket = cm->tls = -1;
	for (i = 0; i < sizeof(large); i++)
		large[i] = (unsigned char)(i * 7);

	server = connection(cm, "HTTP/1.1 503 Service Unavailable\r\n\r\n", &opened);
	check(!opened, "an answer that is not 101 is refused");
	cm_drop_connection(cm);
	close(server);

	/* (a frame may come right behind the opening's answer) */
	server = connection(cm, SWITCHING "\x82\x02hi", &opened);
	check(opened, "the WebSocket opens");
	check(recv(server, request, sizeof(request) - 1, 0) > 0 && !strncmp(request, "GET /cmsocket/ HTTP/1.1\r\n", 25) &&
		strstr(request, "\r\nHost: steam.example:443\r\n") && strstr(request, "\r\nUpgrade: websocket\r\n") &&
		strstr(request, "\r\nSec-WebSocket-Version: 13\r\n"), "the request asks for Steam's WebSocket");
	check(cm_receive_packet(cm, 0, &data, &data_size) == 1 && data_size == 2 && !memcmp(data, "hi", 2),
		"a frame behind the opening's answer is kept");
	free(data);
	check(cm_receive_packet(cm, 0, &data, &data_size) == 0 && cm->connected, "nothing sent is a timeout, not a failure");

	/* (a frame that comes in two parts, with a timeout between them) */
	put(server, "\x82\x04st", 4);
	check(cm_receive_packet(cm, 0, &data, &data_size) == 0, "half a frame is no packet");
	put(server, "op", 2);
	check(cm_receive_packet(cm, 0, &data, &data_size) == 1 && data_size == 4 && !memcmp(data, "stop", 4),
		"a frame's halves are put together");
	free(data);

	/* (a message in fragments, a ping between them, which is answered) */
	frame(server, 0x02, large, 3000);
	frame(server, 0x89, "ping", 4);
	frame(server, 0x80, large + 3000, 2000);
	check(cm_receive_packet(cm, 0, &data, &data_size) == 1 && data_size == sizeof(large) &&
		!memcmp(data, large, sizeof(large)), "a message's fragments are put together");
	free(data);
	check(client_frame(server, &first, got) == 4 && first == 0x8A && !memcmp(got, "ping", 4), "a ping is answered");

	check(cm_send_packet(cm, large, sizeof(large)), "a packet is sent");
	check(client_frame(server, &first, got) == sizeof(large) && first == 0x82 && !memcmp(got, large, sizeof(large)),
		"a packet is one binary frame");

	/* (messages queued belong to the connection they came on) */
	copy = malloc(size);
	memcpy(copy, multi, size);
	check(cm_parse(cm, copy, size, 0) == NULL && cm->queued && !cm->queued->next &&
		cm->queued->emsg == EMSG_CLIENT_LOGON_RESPONSE, "a Multi holds a logon answer");
	put(server, "\x82\x09half", 6);
	check(cm_receive_packet(cm, 0, &data, &data_size) == 0 && cm->received.size, "half a frame is kept");
	cm_drop_connection(cm);
	check(!cm->queued && !cm->received.size && !cm->message.size, "dropping the connection clears what it said");
	close(server);

	server = connection(cm, SWITCHING, &opened);
	put(server, "\x82\x7f\xff\xff\xff\xff\xff\xff\xff\xff", 10);
	check(opened && cm_receive_packet(cm, 0, &data, &data_size) == -1 && !cm->connected, "a frame past the limit is refused");
	close(server);

	server = connection(cm, SWITCHING, &opened);
	frame(server, 0x88, "\x03\xe8", 2);
	check(opened && cm_receive_packet(cm, 0, &data, &data_size) == -1 && !cm->connected, "a close ends the connection");
	steam_cm_close(cm);
	close(server);
	puts(failed ? "failed" : "handshake ok");
	return failed;
}
