#include "host_endpoints.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#pragma comment(lib, "iphlpapi.lib")

#include <chrono>
#include <vector>

namespace nat::host_endpoints
{
	namespace
	{
		void ensure_winsock()
		{
			static const bool ready = []
			{
				WSADATA data{};
				return WSAStartup(MAKEWORD(2, 2), &data) == 0;
			}();

			(void)ready;
		}

		bool is_usable_ipv4(const std::string& ip)
		{
			in_addr parsed{};
			if (InetPtonA(AF_INET, ip.data(), &parsed) != 1)
			{
				return false;
			}

			// Same rule as network::is_connectable_address: a real unicast IPv4, not 0.x, 127.x or 224+.
			const auto* bytes = reinterpret_cast<const unsigned char*>(&parsed.S_un.S_addr);
			return bytes[0] != 0 && bytes[0] != 127 && bytes[0] < 224;
		}

		// A Radmin (26.x) / Hamachi (25.x) address, if present; these VPNs bypass NAT.
		std::string vpn_ip()
		{
			ULONG length = 15000;
			std::vector<unsigned char> buffer(length);
			auto* adapter_info = reinterpret_cast<IP_ADAPTER_INFO*>(buffer.data());

			if (GetAdaptersInfo(adapter_info, &length) == ERROR_BUFFER_OVERFLOW)
			{
				buffer.resize(length);
				adapter_info = reinterpret_cast<IP_ADAPTER_INFO*>(buffer.data());
			}

			if (GetAdaptersInfo(adapter_info, &length) != NO_ERROR)
			{
				return {};
			}

			std::string radmin_ip;
			std::string hamachi_ip;

			for (auto* adapter = adapter_info; adapter; adapter = adapter->Next)
			{
				const std::string ip = adapter->IpAddressList.IpAddress.String;
				if (ip == "0.0.0.0" || ip.empty())
				{
					continue;
				}

				if (ip.rfind("26.", 0) == 0)
				{
					radmin_ip = ip;
				}
				else if (ip.rfind("25.", 0) == 0)
				{
					hamachi_ip = ip;
				}
			}

			return !radmin_ip.empty() ? radmin_ip : hamachi_ip;
		}
	}

	std::string make_address(const std::string& ip, const uint16_t port)
	{
		if (ip.empty() || port < 1024 || !is_usable_ipv4(ip))
		{
			return {};
		}

		return ip + ":" + std::to_string(port);
	}

	std::string local_ip()
	{
		ensure_winsock();

		std::string ip;
		const SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (sock == INVALID_SOCKET)
		{
			return ip;
		}

		sockaddr_in target{};
		target.sin_family = AF_INET;
		target.sin_port = htons(53);
		(void)InetPtonA(AF_INET, "8.8.8.8", &target.sin_addr);

		// connect() on UDP only selects a route; nothing is transmitted.
		if (connect(sock, reinterpret_cast<sockaddr*>(&target), sizeof(target)) == 0)
		{
			sockaddr_in local{};
			int length = sizeof(local);
			if (getsockname(sock, reinterpret_cast<sockaddr*>(&local), &length) == 0)
			{
				char buffer[INET_ADDRSTRLEN]{};
				inet_ntop(AF_INET, &local.sin_addr, buffer, sizeof(buffer));
				ip = buffer;
			}
		}

		closesocket(sock);
		return ip;
	}

	candidates discover(const uint16_t port)
	{
		// Socket + adapter enumeration are syscall-heavy, and this is called per packet sent.
		static candidates cached{};
		static uint16_t cached_port{};
		static std::chrono::steady_clock::time_point expiry{};

		const auto now = std::chrono::steady_clock::now();
		if (now >= expiry || port != cached_port)
		{
			cached.lan = make_address(local_ip(), port);
			cached.vpn = make_address(vpn_ip(), port);
			cached_port = port;
			expiry = now + std::chrono::seconds(60);
		}

		return cached;
	}

	std::string preferred(const bool hosting, const std::string& observed_public, const candidates& local)
	{
		// Deliberately free of rendezvous state: a dead rendezvous server cannot disarm the
		// direct, port-forward, LAN or VPN paths.
		if (!hosting)
		{
			return {};
		}

		// Fallback priority when punching fails: public (port-forward) > VPN > LAN.
		if (!observed_public.empty())
		{
			return observed_public;
		}

		return !local.vpn.empty() ? local.vpn : local.lan;
	}
}
