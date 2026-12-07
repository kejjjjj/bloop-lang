#include "std/lib/fs/stdfs.hpp"
#include "std/lib/common.hpp"
#include "vm/heap/heap.hpp"
#include "utils/filesystem.hpp"
#include "utils/fmt.hpp"

#include <algorithm>
#include <cctype>
#include <ranges>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

using namespace bloop::vm;
using namespace bloop::standard;
using namespace bloop::standard::lib;

// std.fs: files and directories.
// failures that a script can't prevent (missing files, permissions...) return undefined or false,
// using a path outside of the environment's file system root terminates the script

namespace {
	namespace fs = std::filesystem;

	// strings are utf-8, but std::filesystem::path(std::string) uses the ANSI code page on windows
	[[nodiscard]] fs::path ToPath(bloop::BloopStringView str) {
		return fs::path(std::u8string(reinterpret_cast<const char8_t*>(str.data()), str.size()));
	}
	[[nodiscard]] bloop::BloopString FromPath(const fs::path& path) {
		const auto str = path.u8string();
		return bloop::BloopString(reinterpret_cast<const char*>(str.data()), str.size());
	}

	[[nodiscard]] bool IsReservedComponent(bloop::BloopStringView part) {
#ifdef _WIN32
		if (part.find(':') != bloop::BloopStringView::npos)
			return true; // NTFS alternate data stream or drive specifier inside a component
		const auto dot = part.find('.');
		const auto base = dot == bloop::BloopStringView::npos ? part : part.substr(0, dot);
		std::string upper(base.size(), '\0');
		std::transform(base.begin(), base.end(), upper.begin(), [](char c) {
			return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
		});
		if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL")
			return true;
		if (upper.size() == 4 && (upper.starts_with("COM") || upper.starts_with("LPT")) && upper[3] >= '1' && upper[3] <= '9')
			return true;
#else
		(void)part;
#endif
		return false;
	}

	// the file that a script means: relative to the root if the environment has one, and never outside of it
	[[nodiscard]] fs::path Resolve(VM& vm, const char* function, StringArg path, bool allowRoot = true) {
		const auto str = path.View();

		if (str.empty())
			Fail(bloop::fmt::format(BLOOPTEXT("std.fs.{}: the path is empty"), function));
		if (str.find('\0') != bloop::BloopStringView::npos)
			Fail(bloop::fmt::format(BLOOPTEXT("std.fs.{}: the path contains a null character"), function));

		const auto& root = vm.GetEnvironment().m_oFileSystemRoot;
		if (root.empty())
			return ToPath(str);

		const auto relPath = ToPath(str);
		const auto normalizedRoot = bloop::filesystem::Normalize(root);
		auto result = bloop::filesystem::Normalize(normalizedRoot / relPath);

		if (normalizedRoot.empty() || result.empty() || !bloop::filesystem::IsInside(result, normalizedRoot))
			Fail(bloop::fmt::format(BLOOPTEXT("std.fs.{}: \"{}\" is outside of the directory that scripts can access"), function, bloop::BloopString(str)));

		for (const auto& component : result.lexically_relative(normalizedRoot)) {
			if (IsReservedComponent(FromPath(component)))
				Fail(bloop::fmt::format(BLOOPTEXT("std.fs.{}: \"{}\" is not an allowed path"), function, bloop::BloopString(str)));
		}

		if (!allowRoot && result == normalizedRoot)
			Fail(bloop::fmt::format(BLOOPTEXT("std.fs.{}: \"{}\" can't target the root directory"), function, bloop::BloopString(str)));

		return result;
	}

	// the contents of a file, or undefined if it can't be read
	std::optional<bloop::BloopString> Read(VM& vm, StringArg path) {
		const auto file = Resolve(vm, "read", path);

		std::error_code ec;
		if (!fs::is_regular_file(file, ec))
			return std::nullopt;

		const auto fileSize = fs::file_size(file, ec);
		if (ec)
			return std::nullopt;

		const auto heapLimit = vm.GetLimits().m_uHeapBytes;
		constexpr std::uintmax_t DEFAULT_MAX_FILE_READ = 64u * 1024u * 1024u;
		const auto maxRead = heapLimit ? std::min<std::uintmax_t>(heapLimit, DEFAULT_MAX_FILE_READ) : DEFAULT_MAX_FILE_READ;
		if (fileSize > maxRead)
			Fail(bloop::fmt::format(BLOOPTEXT("std.fs.read: file is too large ({} bytes, limit {})"), fileSize, maxRead));

		std::ifstream stream(file, std::ios::binary);
		if (!stream)
			return std::nullopt;

		bloop::BloopString contents(static_cast<std::size_t>(fileSize), '\0');
		if (fileSize > 0u)
			stream.read(contents.data(), static_cast<std::streamsize>(fileSize));
		if (stream.bad())
			return std::nullopt;
		contents.resize(static_cast<std::size_t>(stream.gcount()));

		return contents;
	}

	bloop::BloopBool WriteFile(VM& vm, const char* function, StringArg path, StringArg text, std::ios::openmode mode) {
		const auto file = Resolve(vm, function, path, false);

		std::ofstream stream(file, std::ios::binary | mode);
		if (!stream)
			return false;

		const auto data = text.View();
		stream.write(data.data(), static_cast<std::streamsize>(data.size()));
		stream.close();
		return !stream.fail();
	}

	// replaces the file (creates it if needed), returns whether it worked
	bloop::BloopBool Write(VM& vm, StringArg path, StringArg text) {
		return WriteFile(vm, "write", path, text, std::ios::trunc);
	}
	// adds to the end of the file (creates it if needed), returns whether it worked
	bloop::BloopBool Append(VM& vm, StringArg path, StringArg text) {
		return WriteFile(vm, "append", path, text, std::ios::app);
	}

	bloop::BloopBool Exists(VM& vm, StringArg path) {
		std::error_code ec;
		return fs::exists(Resolve(vm, "exists", path), ec);
	}
	bloop::BloopBool IsFile(VM& vm, StringArg path) {
		std::error_code ec;
		return fs::is_regular_file(Resolve(vm, "is_file", path), ec);
	}
	bloop::BloopBool IsDirectory(VM& vm, StringArg path) {
		std::error_code ec;
		return fs::is_directory(Resolve(vm, "is_dir", path), ec);
	}

	// the names of the files and directories in a directory (sorted), or undefined if it can't be listed
	Value List(VM& vm, StringArg path) {
		const auto directory = Resolve(vm, "list", path);

		std::error_code ec;
		auto itr = fs::directory_iterator(directory, ec);
		if (ec)
			return Value{};

		std::vector<bloop::BloopString> names;
		for (const auto end = fs::directory_iterator(); itr != end; itr.increment(ec)) {
			if (ec)
				return Value{};
			if (static_cast<bloop::BloopInt>(names.size()) >= MAX_ARRAY_LENGTH)
				Fail(BLOOPTEXT("std.fs.list: too many files"));
			names.push_back(FromPath(itr->path().filename()));
		}
		std::ranges::sort(names);

		auto& heap = vm.GetHeap();
		RootScope scope(vm.GetGC());
		const auto result = scope.Keep(heap.AllocArray(names.size()));

		for (std::size_t i = 0; i < names.size(); i++) {
			auto* name = heap.AllocString(names[i].data(), names[i].size());
			result->array.values[i] = Value{ name };
			vm.GetGC().WriteBarrier(result.Obj(), name);
		}
		return result.Get();
	}

	// creates the directory and any missing parents, returns whether the directory exists now
	bloop::BloopBool MakeDirectory(VM& vm, StringArg path) {
		const auto directory = Resolve(vm, "make_dir", path);
		std::error_code ec;
		fs::create_directories(directory, ec);
		return fs::is_directory(directory, ec);
	}

	// removes a file or an empty directory (never anything recursively), returns whether something was removed
	bloop::BloopBool Remove(VM& vm, StringArg path) {
		std::error_code ec;
		return fs::remove(Resolve(vm, "remove", path, false), ec);
	}

	// moves or renames a file or a directory, returns whether it worked
	bloop::BloopBool Rename(VM& vm, StringArg from, StringArg to) {
		const auto source = Resolve(vm, "rename", from, false);
		const auto destination = Resolve(vm, "rename", to, false);
		std::error_code ec;
		fs::rename(source, destination, ec);
		return !ec;
	}
}

NativeDef bloop::standard::GetFileSystemDefinitions() {
	return NativeDef(BLOOPTEXT("fs"), NativeObject{
		.m_oFields = {
			NativeField(BLOOPTEXT("read"), Bind<&Read>()),
			NativeField(BLOOPTEXT("write"), Bind<&Write>()),
			NativeField(BLOOPTEXT("append"), Bind<&Append>()),
			NativeField(BLOOPTEXT("exists"), Bind<&Exists>()),
			NativeField(BLOOPTEXT("is_file"), Bind<&IsFile>()),
			NativeField(BLOOPTEXT("is_dir"), Bind<&IsDirectory>()),
			NativeField(BLOOPTEXT("list"), Bind<&List>()),
			NativeField(BLOOPTEXT("make_dir"), Bind<&MakeDirectory>()),
			NativeField(BLOOPTEXT("remove"), Bind<&Remove>()),
			NativeField(BLOOPTEXT("rename"), Bind<&Rename>()),
		}
	});
}
