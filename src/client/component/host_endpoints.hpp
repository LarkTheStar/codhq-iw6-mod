#pragma once

// Where a hosted private match can be reached *without* the rendezvous server: the LAN address, a
// Radmin/Hamachi address, or the public endpoint the rendezvous reflected back. Game-free on
// purpose, so tests/rendezvous can drive the priority rules on a plain Windows box.

#include <cstdint>
#include <string>

namespace nat::host_endpoints
{
	struct candidates
	{
		std::string lan; // "ip:port"
		std::string vpn; // "ip:port", Radmin (26.x) / Hamachi (25.x)
	};

	// "<ip>:<port>" when the address is usable as a join target, "" otherwise. Mirrors
	// network::is_connectable_address: real IPv4, not 0.x / 127.x / 224+, port >= 1024.
	std::string make_address(const std::string& ip, uint16_t port);

	// The primary adapter's LAN IP via the UDP-connect trick (no packet is sent); "" on failure.
	std::string local_ip();

	// LAN and VPN candidates for this machine at the given game port. Refreshed at most once a
	// minute (so it can be called per packet), and immediately when the port changes.
	candidates discover(uint16_t port);

	// The endpoint a joining friend should be told when punching is unavailable:
	// reflected public (port-forward) > VPN > LAN. Empty when not hosting.
	std::string preferred(bool hosting, const std::string& observed_public, const candidates& local);
}
