#pragma once
#include <cstddef>
#include <cstdint>

// Incoming socket bytes and unsolicited events are delivered even while a command is pending.
namespace EspAt {
void onLine(const char *line);
void onPacket(unsigned link, size_t length, const char *peer, unsigned port);
void onByte(unsigned link, uint8_t byte);
void onDesync();
void setSpeed(bool fast);
void poll();
bool command(const char *command, unsigned timeout = 1200);
bool send(unsigned link, const void *data, size_t size, const char *peer = nullptr, unsigned port = 0);
}
