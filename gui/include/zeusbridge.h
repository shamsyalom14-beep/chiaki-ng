// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
//
// ZeusBridge: receives full controller state from the Zeus app over a
// localhost UDP socket and hands every packet to the stream session as soon
// as it arrives, on its own thread. No virtual pad, no SDL polling timer.
//
// Packet (little endian, 28 bytes):
//   0  char[4] magic "ZEUS"
//   4  u8      version (1)
//   5  u8      flags   (bit0: neutral / Zeus stopped)
//   6  u16     reserved
//   8  u32     sequence number
//  12  u32     buttons (ChiakiControllerButton bitmask)
//  16  u8 l2, u8 r2, u16 reserved
//  20  i16 left_x, left_y, right_x, right_y  (-32768..32767, negative y = up)
//
// Port: 127.0.0.1:51515 by default. Set the environment variable
// CHIAKI_ZEUS_PORT to change it, or to 0 to turn the bridge off.

#ifndef CHIAKI_ZEUSBRIDGE_H
#define CHIAKI_ZEUSBRIDGE_H

#include <chiaki/controller.h>
#include <chiaki/log.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <thread>

class ZeusBridge
{
	public:
		// on_state is called on the bridge thread for every accepted packet,
		// and once with active=false when Zeus goes quiet or sends neutral.
		using StateCallback = std::function<void(const ChiakiControllerState &state, bool active)>;

		ZeusBridge(ChiakiLog *log, StateCallback on_state);
		~ZeusBridge();

		bool IsRunning() const { return running; }
		static uint16_t ConfiguredPort();

	private:
		void Run();

		ChiakiLog *log;
		StateCallback on_state;
		std::atomic<bool> stop{false};
		bool running = false;
		std::thread thread;
#ifdef _WIN32
		uintptr_t sock;
#else
		int sock;
#endif
};

#endif // CHIAKI_ZEUSBRIDGE_H
