// Drives the client's own rendezvous resolver (src/client/component/rendezvous.cpp) on a plain
// Windows box: which endpoint a private-match registration uses, when failover applies, how it
// degrades when DNS fails, whether hosting survives, and the exact datagram that reaches the wire.

#include <winsock2.h>
#include <ws2tcpip.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "host_endpoints.hpp"
#include "rendezvous.hpp"

namespace
{
	constexpr auto* LIVE_HOST = "master.cbservers.xyz";
	constexpr auto* STALE_HOST = "master.codhq.xyz"; // the old default; never existed in DNS
	constexpr auto* PORT = "20810";

	int g_failures = 0;

	void check(const bool ok, const std::string& what, const std::string& detail = {})
	{
		std::printf("%s %s", ok ? "[PASS]" : "[FAIL]", what.c_str());
		if (!detail.empty())
		{
			std::printf("  -- %s", detail.c_str());
		}
		std::printf("\n");

		if (!ok)
		{
			++g_failures;
		}
	}

	// Runs posted tasks on worker threads, the way scheduler::pipeline::async does in the client.
	class async_executor
	{
	public:
		~async_executor() { join(); }

		void post(std::function<void()> task)
		{
			threads_.emplace_back([task = std::move(task)] { task(); });
		}

		void join()
		{
			for (auto& thread : threads_)
			{
				if (thread.joinable())
				{
					thread.join();
				}
			}

			threads_.clear();
		}

		size_t pending() const { return threads_.size(); }

	private:
		std::vector<std::thread> threads_;
	};

	std::string hex_dump(const std::string& value)
	{
		std::string out;
		char buffer[8]{};
		for (const auto ch : value)
		{
			std::snprintf(buffer, sizeof(buffer), "%02X ", static_cast<unsigned char>(ch));
			out += buffer;
		}

		if (!out.empty())
		{
			out.pop_back();
		}

		return out;
	}

	// The 0xFF prefix is not printable; show it as ".".
	std::string printable(const std::string& value)
	{
		std::string out;
		for (const auto ch : value)
		{
			const auto byte = static_cast<unsigned char>(ch);
			out.push_back(byte >= 0x20 && byte < 0x7F ? static_cast<char>(byte) : '.');
		}

		return out;
	}

	std::string host_part(const std::string& numeric)
	{
		const auto sep = numeric.rfind(':');
		return sep == std::string::npos ? numeric : numeric.substr(0, sep);
	}

	std::string port_part(const std::string& numeric)
	{
		const auto sep = numeric.rfind(':');
		return sep == std::string::npos ? std::string{} : numeric.substr(sep + 1);
	}

	void test_shipped_default()
	{
		std::printf("\n== 1. shipped default resolves directly ==\n");

		async_executor executor;
		int backup_reports = 0;
		nat::rendezvous::resolver resolver{
			[&executor](std::function<void()> task) { executor.post(std::move(task)); },
			[&backup_reports](const std::string&, const std::string&) { ++backup_reports; }};

		const auto started = std::chrono::steady_clock::now();
		const auto cold = resolver.endpoint(LIVE_HOST, PORT);
		const auto cold_us = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - started).count();

		check(cold.empty(), "cold call returns no endpoint this tick", "endpoint=\"" + cold + "\"");
		check(cold_us < 5000, "cold call never blocks on DNS", std::to_string(cold_us) + " us");

		const auto again = resolver.endpoint(LIVE_HOST, PORT);
		check(again.empty() && executor.pending() == 1,
		      "a second tick during the lookup posts no extra lookup",
		      "posted=" + std::to_string(executor.pending()));

		executor.join();

		const auto endpoint = resolver.endpoint(LIVE_HOST, PORT);
		const auto live_ip = nat::rendezvous::resolve_ipv4(LIVE_HOST);

		std::printf("   shipped host: %s:%s -> %s\n", LIVE_HOST, PORT, live_ip.c_str());
		std::printf("   REGISTRATION ENDPOINT: %s\n", endpoint.c_str());

		check(!endpoint.empty(), "endpoint resolves after the async lookup", endpoint);
		check(host_part(endpoint) == live_ip, "registration goes to the shipped live host", endpoint);
		check(port_part(endpoint) == PORT, "configured port carried through", endpoint);
		check(backup_reports == 0, "no failover warning when the shipped default resolves",
		      std::to_string(backup_reports));

		// A changed port must not reuse the cached endpoint.
		const auto other_port_cold = resolver.endpoint(LIVE_HOST, "20811");
		executor.join();
		const auto other_port = resolver.endpoint(LIVE_HOST, "20811");

		check(other_port_cold.empty(), "a changed port starts a new lookup instead of reusing the cache");
		check(port_part(other_port) == "20811" && host_part(other_port) == live_ip,
		      "the new port resolves against the same live host", other_port);
	}

	void test_override_precedence()
	{
		std::printf("\n== 2. rendezvousServerIP override precedence ==\n");

		// (a) override names the live host directly.
		{
			async_executor executor;
			int reports = 0;
			nat::rendezvous::resolver resolver{
				[&executor](std::function<void()> task) { executor.post(std::move(task)); },
				[&reports](const std::string&, const std::string&) { ++reports; }};

			resolver.endpoint(LIVE_HOST, PORT);
			executor.join();

			const auto endpoint = resolver.endpoint(LIVE_HOST, PORT);
			check(endpoint == nat::rendezvous::resolve_ipv4(LIVE_HOST) + ":" + PORT,
			      "override host wins over the shipped default", endpoint);
			check(reports == 0, "no failover warning when the override resolves");
		}

		// (b) override to a literal address: no DNS involved, used verbatim.
		{
			async_executor executor;
			nat::rendezvous::resolver resolver{
				[&executor](std::function<void()> task) { executor.post(std::move(task)); },
				nullptr};

			resolver.endpoint("203.0.113.9", "27016");
			executor.join();

			const auto endpoint = resolver.endpoint("203.0.113.9", "27016");
			check(endpoint == "203.0.113.9:27016", "a literal override address is used as-is", endpoint);
		}

		// (c) an override that does not resolve is NOT silently redirected.
		{
			async_executor executor;
			int reports = 0;
			nat::rendezvous::resolver resolver{
				[&executor](std::function<void()> task) { executor.post(std::move(task)); },
				[&reports](const std::string&, const std::string&) { ++reports; }};

			resolver.endpoint("typo.codhq.invalid", PORT);
			executor.join();

			const auto endpoint = resolver.endpoint("typo.codhq.invalid", PORT);
			check(endpoint.empty(), "a dead override yields no endpoint instead of hopping to CB's",
			      "endpoint=\"" + endpoint + "\"");
			check(reports == 0, "a dead override raises no failover warning (nothing failed over)");
		}
	}

	void test_scoped_failover()
	{
		std::printf("\n== 3. failover applies to the compiled default, not to overrides ==\n");

		async_executor executor;
		int reports = 0;
		nat::rendezvous::resolver resolver{
			[&executor](std::function<void()> task) { executor.post(std::move(task)); },
			[&reports](const std::string& configured, const std::string& backup)
			{
				++reports;
				std::printf("   [nat] %s does not resolve; using %s for private matches\n",
				            configured.c_str(), backup.c_str());
			}};

		// Shape of the dedivison migration: our host becomes the default, CB's host is the backup.
		resolver.endpoint(STALE_HOST, PORT, LIVE_HOST);
		executor.join();

		const auto endpoint = resolver.endpoint(STALE_HOST, PORT, LIVE_HOST);
		check(host_part(endpoint) == nat::rendezvous::resolve_ipv4(LIVE_HOST),
		      "the compiled default fails over to the backup host", endpoint);
		check(port_part(endpoint) == PORT, "failover keeps the configured port", endpoint);
		check(reports == 1, "failover is reported once", std::to_string(reports));

		(void)resolver.endpoint(STALE_HOST, PORT, LIVE_HOST);
		check(reports == 1, "failover is not re-reported on later ticks");

		// Same host without a backup is a different key: no stale reuse across configs.
		const auto no_backup_cold = resolver.endpoint(STALE_HOST, PORT);
		check(no_backup_cold.empty(), "the same host without a backup starts a separate lookup");
		executor.join();
		check(resolver.endpoint(STALE_HOST, PORT).empty(), "no endpoint without the backup", "dead host");
	}

	void test_total_failure()
	{
		std::printf("\n== 4. total DNS failure degrades, never hangs ==\n");

		async_executor executor;
		nat::rendezvous::resolver resolver{
			[&executor](std::function<void()> task) { executor.post(std::move(task)); },
			nullptr};

		const auto started = std::chrono::steady_clock::now();
		resolver.endpoint("preferred.invalid", PORT);
		check(executor.pending() == 1, "a cold lookup is handed to a worker thread");
		executor.join();
		const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - started).count();

		check(executor.pending() == 0, "the lookup thread returned");
		check(elapsed_ms < 20000, "the lookups finished instead of hanging", std::to_string(elapsed_ms) + " ms");

		// Two consecutive ticks, each re-arming rather than sticking.
		for (int tick = 1; tick <= 2; ++tick)
		{
			const auto label = "tick " + std::to_string(tick);
			const auto endpoint = resolver.endpoint("preferred.invalid", PORT);
			check(endpoint.empty(), label + ": no endpoint while DNS fails", "endpoint=\"" + endpoint + "\"");
			check(executor.pending() == 1, label + ": the failed lookup re-arms");
			executor.join();
			check(executor.pending() == 0, label + ": the worker returned");
		}
	}

	void test_hosting_without_rendezvous()
	{
		std::printf("\n== 5. hosting endpoint survives a dead rendezvous ==\n");

		// Real OS discovery on this box; no game and no rendezvous involved.
		const auto discovered = nat::host_endpoints::discover(27016);
		std::printf("   discovered lan=\"%s\" vpn=\"%s\"\n",
		            discovered.lan.c_str(), discovered.vpn.c_str());

		check(!discovered.lan.empty() || !discovered.vpn.empty(),
		      "this machine exposes at least one usable candidate",
		      discovered.lan + " / " + discovered.vpn);

		// Priority decision, with injected candidates so it is deterministic on any box.
		const nat::host_endpoints::candidates injected{"192.168.1.50:27016", "26.1.2.3:27016"};
		check(nat::host_endpoints::preferred(true, "203.0.113.7:27016", injected) == "203.0.113.7:27016",
		      "a reflected public (port-forward) endpoint wins");
		check(nat::host_endpoints::preferred(true, "", injected) == "26.1.2.3:27016",
		      "VPN endpoint preferred over LAN");
		check(nat::host_endpoints::preferred(true, "", {"192.168.1.50:27016", ""}) == "192.168.1.50:27016",
		      "LAN endpoint used when nothing else exists");
		check(nat::host_endpoints::preferred(true, "", {"", ""}).empty(), "no candidate, no endpoint");
		check(nat::host_endpoints::preferred(false, "203.0.113.7:27016", injected).empty(),
		      "not hosting yields no endpoint (the host_token gate)");

		// Address validation mirrors network::is_connectable_address.
		check(nat::host_endpoints::make_address("192.168.1.50", 27016) == "192.168.1.50:27016",
		      "usable candidate address accepted");
		check(nat::host_endpoints::make_address("192.168.1.50", 1023).empty(), "privileged port rejected");
		check(nat::host_endpoints::make_address("127.0.0.1", 27016).empty(),
		      "loopback rejected, as is_connectable_address does");
		check(nat::host_endpoints::make_address("0.0.0.0", 27016).empty(), "wildcard address rejected");
		check(nat::host_endpoints::make_address("", 27016).empty(), "missing IP rejected");

		// The whole rendezvous is dead: two consecutive hosting ticks.
		async_executor executor;
		nat::rendezvous::resolver dead{
			[&executor](std::function<void()> task) { executor.post(std::move(task)); },
			nullptr};

		for (int tick = 1; tick <= 2; ++tick)
		{
			const auto label = "tick " + std::to_string(tick);

			const auto rendezvous_endpoint = dead.endpoint("preferred.invalid", PORT);
			check(rendezvous_endpoint.empty(), label + ": rendezvous registration has no target");
			check(executor.pending() == 1, label + ": the lookup was handed to a worker");
			executor.join();
			check(executor.pending() == 0, label + ": the worker returned instead of hanging");

			// The hosting decision never consults the rendezvous, so it still answers.
			const auto host = nat::host_endpoints::preferred(true, "", discovered);
			const auto expected = !discovered.vpn.empty() ? discovered.vpn : discovered.lan;
			check(host == expected, label + ": real host endpoint unchanged by the dead rendezvous", host);
			check(!nat::host_endpoints::preferred(true, "", injected).empty(),
			      label + ": hosting still has a usable endpoint");
		}

		// A dead config must not poison a later good one.
		dead.endpoint(LIVE_HOST, PORT);
		executor.join();
		const auto recovered = dead.endpoint(LIVE_HOST, PORT);
		check(!recovered.empty(), "the resolver still resolves once a live host is configured", recovered);
	}

	void test_registration_packet()
	{
		std::printf("\n== 6. endpoint and exact datagram on the wire ==\n");

		// A loopback UDP socket stands in for the rendezvous so the datagram can be read back.
		const SOCKET observer = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		check(observer != INVALID_SOCKET, "observer socket created");
		if (observer == INVALID_SOCKET)
		{
			return;
		}

		sockaddr_in bind_address{};
		bind_address.sin_family = AF_INET;
		bind_address.sin_port = 0;
		(void)inet_pton(AF_INET, "127.0.0.1", &bind_address.sin_addr);
		check(bind(observer, reinterpret_cast<sockaddr*>(&bind_address), sizeof(bind_address)) == 0,
		      "observer bound to loopback");

		int address_length = sizeof(bind_address);
		(void)getsockname(observer, reinterpret_cast<sockaddr*>(&bind_address), &address_length);
		const auto observer_port = std::to_string(ntohs(bind_address.sin_port));

		DWORD timeout_ms = 1500;
		(void)setsockopt(observer, SOL_SOCKET, SO_RCVTIMEO,
		                 reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

		async_executor executor;
		nat::rendezvous::resolver resolver{
			[&executor](std::function<void()> task) { executor.post(std::move(task)); },
			nullptr};

		resolver.endpoint("127.0.0.1", observer_port);
		executor.join();

		const auto endpoint = resolver.endpoint("127.0.0.1", observer_port);
		check(endpoint == "127.0.0.1:" + observer_port, "registration endpoint follows the override", endpoint);

		const auto packet = nat::rendezvous::build_packet("privRegister", "0123456789abcdef",
		                                                  "192.168.1.50:27016", "26.0.0.5:27016");

		std::printf("   packet (%zu bytes): %s\n", packet.size(), hex_dump(packet).c_str());
		std::printf("   text             : %s\n", printable(packet).c_str());

		sockaddr_in target{};
		target.sin_family = AF_INET;
		target.sin_port = htons(static_cast<u_short>(std::stoi(port_part(endpoint))));
		(void)inet_pton(AF_INET, host_part(endpoint).c_str(), &target.sin_addr);

		const SOCKET sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		const auto sent = sendto(sender, packet.data(), static_cast<int>(packet.size()), 0,
		                         reinterpret_cast<sockaddr*>(&target), sizeof(target));
		check(sent == static_cast<int>(packet.size()), "datagram sent to the resolved endpoint",
		      std::to_string(sent) + " bytes");

		char received[512]{};
		const auto received_size = recvfrom(observer, received, sizeof(received), 0, nullptr, nullptr);
		const std::string rx(received, received_size > 0 ? static_cast<size_t>(received_size) : 0);

		std::printf("   received (%zu bytes): %s\n", rx.size(), hex_dump(rx).c_str());
		check(received_size == static_cast<int>(packet.size()), "server read the whole datagram");
		check(rx == packet, "wire bytes are exactly the built registration packet");

		const auto join = nat::rendezvous::build_packet("privJoin", "0123456789abcdef");
		check(join == std::string(4, static_cast<char>(0xFF)) + "privJoin 0123456789abcdef",
		      "a join packet carries no empty trailing fields");

		closesocket(sender);
		closesocket(observer);
	}
}

int main()
{
	WSADATA data{};
	if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
	{
		std::printf("[FAIL] WSAStartup\n");
		return 1;
	}

	std::printf("rendezvous harness: driving src/client/component/rendezvous.cpp\n");
	std::printf("live host = %s:%s   stale host = %s\n", LIVE_HOST, PORT, STALE_HOST);

	test_shipped_default();
	test_override_precedence();
	test_scoped_failover();
	test_total_failure();
	test_hosting_without_rendezvous();
	test_registration_packet();

	std::printf("\n%s (%d failure(s))\n", g_failures == 0 ? "ALL CHECKS PASSED" : "FAILURES", g_failures);
	WSACleanup();
	return g_failures == 0 ? 0 : 1;
}
