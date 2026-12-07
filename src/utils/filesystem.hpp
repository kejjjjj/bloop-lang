#pragma once

#include <filesystem>
#include <system_error>

namespace bloop::filesystem {

	// an absolute path without "." and "..", with symlinks resolved as far as the path exists.
	// returns an empty path on error (failing closed rather than skipping symlink resolution)
	[[nodiscard]] inline std::filesystem::path Normalize(const std::filesystem::path& path) {
		std::error_code ec;
		auto result = std::filesystem::weakly_canonical(path, ec);
		if (ec)
			return {};
		return result;
	}

	// whether `path` is `directory` or somewhere inside it (both normalized)
	[[nodiscard]] inline bool IsInside(const std::filesystem::path& path, const std::filesystem::path& directory) {
		if (path.empty() || directory.empty())
			return false;
		const auto relative = path.lexically_relative(directory);
		if (relative.empty())
			return false; // different roots (another drive on windows)

		const auto first = *relative.begin();
		return first != std::filesystem::path("..");
	}
}
