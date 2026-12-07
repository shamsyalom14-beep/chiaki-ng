// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include "zeusbridge.h"

#include <chiaki/log.h>

#include <chrono>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#define ZEUS_INVALID_SOCKET ((uintptr_t)INVALID_SOCKET)
#define ZEUS_CLOSE(s) closesocket((SOCKET)(s))
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#define ZEUS_INVALID_SOCKET (-1)
#define ZEUS_CLOSE(s) close(s)
#endif

#define ZEUS_DEFAULT_PORT 51515
#define ZEUS_PACKET_SIZE 28
#define ZEUS_VERSION 1
#define ZEUS_FLAG_NEUTRAL 0x01
// No packet for this long while active: treat Zeus as stopped and release everything.
#define ZEUS_QUIET_TIMEOUT_MS 250

static uint16_t rd_u16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd_u32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static int16_t rd_i16(const uint8_t *p) { return (int16_t)rd_u16(p); }

uint16_t ZeusBridge::ConfiguredPort()
{
	const char *env = std::getenv("CHIAKI_ZEUS_PORT");
	if(!env || !*env)
		return ZEUS_DEFAULT_PORT;
	long v = std::strtol(env, nullptr, 10);
	if(v <= 0 || v > 65535)
		return 0;
	return (uint16_t)v;
}

ZeusBridge::ZeusBridge(ChiakiLog *log, StateCallback on_state)
	: log(log), on_state(std::move(on_state)), sock(ZEUS_INVALID_SOCKET)
{
	uint16_t port = ConfiguredPort();
	if(!port)
	{
		CHIAKI_LOGI(log, "Zeus bridge disabled (CHIAKI_ZEUS_PORT=0)");
		return;
	}

	sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if(sock == ZEUS_INVALID_SOCKET)
	{
		CHIAKI_LOGE(log, "Zeus bridge: socket() failed");
		return;
	}

	// Wake up regularly so the quiet timeout and shutdown are noticed.
#ifdef _WIN32
	DWORD tv = 50;
	setsockopt((SOCKET)sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
#else
	struct timeval tv = { 0, 50 * 1000 };
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif

	struct sockaddr_in addr;
	std::memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons(port);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // localhost only
	if(bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0)
	{
		CHIAKI_LOGE(log, "Zeus bridge: could not bind 127.0.0.1:%u (port in use?)", (unsigned)port);
		ZEUS_CLOSE(sock);
		sock = ZEUS_INVALID_SOCKET;
		return;
	}

	running = true;
	thread = std::thread([this] { Run(); });
	CHIAKI_LOGI(log, "Zeus bridge listening on 127.0.0.1:%u", (unsigned)port);
}

ZeusBridge::~ZeusBridge()
{
	stop = true;
	if(thread.joinable())
		thread.join();
	if(sock != ZEUS_INVALID_SOCKET)
		ZEUS_CLOSE(sock);
}

static uint64_t now_ms()
{
	using namespace std::chrono;
	return (uint64_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void ZeusBridge::Run()
{
#ifdef _WIN32
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
	bool active = false;
	bool have_seq = false;
	uint32_t last_seq = 0;
	uint64_t last_packet_ms = 0;
	uint8_t buf[64];

	while(!stop)
	{
#ifdef _WIN32
		int n = recv((SOCKET)sock, (char *)buf, sizeof(buf), 0);
#else
		int n = (int)recv(sock, buf, sizeof(buf), 0);
#endif
		if(n < ZEUS_PACKET_SIZE || std::memcmp(buf, "ZEUS", 4) != 0 || buf[4] != ZEUS_VERSION)
		{
			// timeout, error or junk
			if(active && now_ms() - last_packet_ms > ZEUS_QUIET_TIMEOUT_MS)
			{
				ChiakiControllerState idle;
				chiaki_controller_state_set_idle(&idle);
				on_state(idle, false);
				active = false;
				have_seq = false;
				CHIAKI_LOGI(log, "Zeus bridge: no input for %d ms, released controls", ZEUS_QUIET_TIMEOUT_MS);
			}
			continue;
		}

		uint32_t seq = rd_u32(buf + 8);
		if(have_seq)
		{
			int32_t diff = (int32_t)(seq - last_seq);
			// Drop late/duplicate packets. A big jump back means Zeus restarted.
			if(diff <= 0 && diff > -10000)
				continue;
		}
		have_seq = true;
		last_seq = seq;
		last_packet_ms = now_ms();

		ChiakiControllerState state;
		chiaki_controller_state_set_idle(&state);
		bool neutral = (buf[5] & ZEUS_FLAG_NEUTRAL) != 0;
		if(!neutral)
		{
			state.buttons = rd_u32(buf + 12) & 0xffff; // digital buttons only
			state.l2_state = buf[16];
			state.r2_state = buf[17];
			state.left_x = rd_i16(buf + 20);
			state.left_y = rd_i16(buf + 22);
			state.right_x = rd_i16(buf + 24);
			state.right_y = rd_i16(buf + 26);
		}

		if(!active && !neutral)
			CHIAKI_LOGI(log, "Zeus bridge: receiving input");
		active = !neutral;
		on_state(state, active);
	}
}
