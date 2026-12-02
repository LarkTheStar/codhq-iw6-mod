#pragma once

// Private-match rendezvous *server* selection: resolves the configured host off-thread, optionally
// failing over to a backup, and frames the datagrams sent to it. Depends on nothing from the game,
// so tests/rendezvous drives the same code on a plain Windows box. See docs/rendezvous.md.
//
// The other half of a private match — where this machine can be reached directly (LAN/VPN/public) —
// lives in host_endpoints.*.

#include <functional>
#include <mutex>
#include <string>

namespace nat::rendezvous
{
	// Blocking IPv4 lookup; call off the main thread. Empty when the name does not resolve.
	std::string resolve_ipv4(const std::string& host);

	// Resolves one configured host, off-thread, once per config, with retry after failure.
	class resolver
	{
	public:
		// Runs a task off the calling thread (nat.cpp: the async scheduler pipeline).
		using poster = std::function<void(std::function<void()>)>;
		// Called once when the backup host answered instead of the configured one.
		using reporter = std::function<void(const std::string& configured, const std::string& backup)>;

		resolver(poster post, reporter on_backup);

		// Non-blocking: "ip:port" once resolved, "" while pending or after a failed lookup (which
		// re-arms the next call, so an offline start recovers). `backup_host` is tried only when the
		// configured host does not resolve; pass "" to disable failover.
		std::string endpoint(const std::string& host, const std::string& port,
		                     const std::string& backup_host = {});

	private:
		enum class status
		{
			resolved,  // numeric endpoint available for this key
			in_flight, // a lookup is already running for this key
			start,     // nothing cached: the caller must post a lookup and complete() it
		};

		status query(const std::string& key, std::string& numeric, bool& backup_used);
		void complete(const std::string& key, const std::string& numeric, bool backup_used);

		std::mutex mutex_;
		std::string key_;
		std::string numeric_;
		bool backup_used_{false};
		bool resolving_{false};
		bool warned_{false};
		poster post_;
		reporter on_backup_;
	};

	// The exact datagram nat.cpp sends: 0xFF x4, command, ' ', then the space-joined fields.
	// Mirrors network::send()'s framing; keep the two in step.
	std::string build_packet(const std::string& command, const std::string& token,
	                         const std::string& lan = {}, const std::string& vpn = {});
}
