#include "properties.hpp"

#include <gsl/gsl>

#include <ShlObj.h>

namespace utils::properties
{
	std::filesystem::path get_appdata_path()
	{
		PWSTR path;
		if (!SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path)))
		{
			throw std::runtime_error("Failed to read APPDATA path!");
		}

		auto _ = gsl::finally([&path]
		{
			CoTaskMemFree(path);
		});

		static auto appdata = std::filesystem::path(path) / "alterware";
		return appdata;
	}

	std::filesystem::path get_key_path()
	{
		PWSTR path;
		if (!SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path)))
		{
			throw std::runtime_error("Failed to read APPDATA path!");
		}

		auto _ = gsl::finally([&path]
		{
			CoTaskMemFree(path);
		});

		static auto appdata = std::filesystem::path(path) / "codhq";

		// Older builds kept the keys under the CB folder; carry them forward once.
		static const bool migrated = [&]
		{
			const auto legacy = std::filesystem::path(path) / "cbservers";
			std::error_code ec;
			if (!std::filesystem::exists(legacy, ec) || std::filesystem::exists(appdata, ec))
			{
				return false;
			}

			std::filesystem::copy(legacy, appdata,
			                      std::filesystem::copy_options::recursive | std::filesystem::copy_options::skip_existing, ec);
			return !ec;
		}();

		(void)migrated;
		return appdata;
	}
}
