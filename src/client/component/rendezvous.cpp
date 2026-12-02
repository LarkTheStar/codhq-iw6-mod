#include "rendezvous.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <utility>

namespace nat::rendezvous
{
	namespace
	{
		// getaddrinfo needs Winsock once per process. The client initialises it elsewhere, but a
		// harness (or an early call) must not depend on that ordering.
		void ensure_winsock()
		{
			static const bool ready = []
			{
				WSADATA data{};
				return WSAStartup(MAKEWORD(2, 2), &data) == 0;
			}();

			(void)ready;
		}

		// The backup is part of the key: the same host resolves differently with and without it, so
		// a result from one config must never be served to the other.
		std::string make_key(const std::string& host, const std::string& port, const std::string& backup_host)
		{
			return host + ":" + port + '|' + backup_host;
		}

		// "ip:port" of the first host that resolves. Blocking; async pipeline only.
		std::string resolve_host(const std::string& host, const std::string& port,
		                         const std::string& backup_host, bool& backup_used)
		{
			backup_used = false;
			if (port.empty())
			{
				return {};
			}

			auto ip = resolve_ipv4(host);
			if (ip.empty() && !backup_host.empty())
			{
				ip = resolve_ipv4(backup_host);
				backup_used = !ip.empty();
			}

			return ip.empty() ? std::string{} : ip + ":" + port;
		}
	}

	std::string resolve_ipv4(const std::string& host)
	{
		if (host.empty())
		{
			return {};
		}

		ensure_winsock();

		addrinfo hints{};
		hints.ai_family = AF_INET;
		hints.ai_socktype = SOCK_DGRAM;

		addrinfo* result = nullptr;
		if (getaddrinfo(host.data(), nullptr, &hints, &result) != 0 || !result)
		{
			return {};
		}

		char buffer[INET_ADDRSTRLEN]{};
		inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(result->ai_addr)->sin_addr, buffer, sizeof(buffer));
		freeaddrinfo(result);
		return buffer;
	}

	resolver::resolver(poster post, reporter on_backup)
		: post_(std::move(post)),
		  on_backup_(std::move(on_backup))
	{
	}

	std::string resolver::endpoint(const std::string& host, const std::string& port,
	                               const std::string& backup_host)
	{
		const auto key = make_key(host, port, backup_host);

		std::string numeric;
		bool backup_used = false;
		const auto state = query(key, numeric, backup_used);

		if (state == status::start)
		{
			// The caller is the game thread: hand the blocking lookup to the worker pipeline and
			// report "not yet" this tick. Nothing here waits on DNS.
			post_([this, key, host, port, backup_host]
			{
				bool used = false;
				const auto value = resolve_host(host, port, backup_host, used);
				complete(key, value, used);
			});
			return {};
		}

		if (state != status::resolved)
		{
			return {};
		}

		if (backup_used && !warned_)
		{
			warned_ = true;
			if (on_backup_)
			{
				on_backup_(host, backup_host);
			}
		}

		return numeric;
	}

	resolver::status resolver::query(const std::string& key, std::string& numeric, bool& backup_used)
	{
		std::lock_guard<std::mutex> lock(mutex_);

		if (key_ == key)
		{
			if (!numeric_.empty())
			{
				numeric = numeric_;
				backup_used = backup_used_;
				return status::resolved;
			}

			if (resolving_)
			{
				return status::in_flight;
			}
		}

		// Cold key, or a key whose last attempt failed: arm a fresh attempt. A failure must never
		// stick, or a machine that was offline when the match started could never register.
		resolving_ = true;
		key_ = key;
		return status::start;
	}

	void resolver::complete(const std::string& key, const std::string& numeric, const bool backup_used)
	{
		std::lock_guard<std::mutex> lock(mutex_);
		key_ = key;
		numeric_ = numeric;
		backup_used_ = backup_used;
		resolving_ = false;
	}

	std::string build_packet(const std::string& command, const std::string& token,
	                         const std::string& lan, const std::string& vpn)
	{
		std::string data = token;
		if (!lan.empty())
		{
			data += " " + lan;
		}

		if (!vpn.empty())
		{
			data += " " + vpn;
		}

		std::string packet(4, static_cast<char>(0xFF));
		packet.append(command);
		packet.push_back(' ');
		packet.append(data);
		return packet;
	}
}
