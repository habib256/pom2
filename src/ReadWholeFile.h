// POM2 — GPL-3.0-or-later
//
// ReadWholeFile — a file read to its end, or an error. Never a part of it.
//
// A `std::ifstream` cannot tell the two apart everywhere: where the C++
// library is libc++ (macOS, the browser build), a read that FAILS half-way
// leaves eof() true and bad() false, as the end of the file does. [D] LLVM
// llvmorg-19.1.0 libcxx/include/fstream, basic_filebuf::underflow: it takes
// fread's short count and never asks ferror; measured on macOS 15
// (2026-12-23). `if (f.bad())` after a read loop was therefore a guard that
// never fired there, and state.cfg came back as its first 4 KB, which the next
// save wrote over the whole file. C stdio does report it: ferror().
//
// So: one handle, fread to the end, ferror. No size is taken first. A size
// read apart from the contents raced a second POM2's save, and a pipe
// (`pom2_dos33 … put /dev/stdin X.TXT`) has none.
//
// Use it for anything that is then stored, saved back, hashed or run.

#ifndef POM2_READ_WHOLE_FILE_H
#define POM2_READ_WHOLE_FILE_H

#include "Utf8Path.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <system_error>
#include <vector>

namespace pom2 {

enum class FileRead {
    Ok,          ///< every byte, up to the end of the file
    CannotOpen,
    Failed,      ///< opened, but a read failed before the end (or a folder)
    TooLarge,    ///< more than the caller's cap
};

/// Hand every byte of `in`, from where it stands, to `take(data, count)`.
template <class Take>
FileRead readStreamToEnd(std::FILE* in, std::size_t cap, Take&& take)
{
    std::vector<char> chunk(64u * 1024u);
    std::size_t total = 0;
    for (;;) {
        const std::size_t got = std::fread(chunk.data(), 1, chunk.size(), in);
        if (std::ferror(in)) return FileRead::Failed;
        if (got == 0) return FileRead::Ok;
        if (got > cap - total) return FileRead::TooLarge;
        total += got;
        take(chunk.data(), got);
    }
}

/// `path` in pieces, for a caller that keeps none of it (a checksum). What was
/// taken before anything but Ok is not the file.
template <class Take>
FileRead readFilePieces(const std::filesystem::path& path, std::size_t cap, Take&& take)
{
    struct Close { void operator()(std::FILE* f) const { std::fclose(f); } };
    const std::unique_ptr<std::FILE, Close> in(fopenUtf8(utf8(path), "rb"));
    if (!in) return FileRead::CannotOpen;
    return readStreamToEnd(in.get(), cap, take);
}

/// The whole of `path` into `out` (a std::string or a vector of bytes), which
/// is left empty unless the answer is Ok. A regular file whose read fails is
/// opened and read once more: the first handle may be on a file another
/// process has just replaced, on a share that then drops the old one.
template <class Bytes>
FileRead readWholeFile(const std::filesystem::path& path, Bytes& out,
                       std::size_t cap = std::numeric_limits<std::size_t>::max())
{
    FileRead result = FileRead::Failed;
    for (int attempt = 0; attempt < 2; ++attempt) {
        out.clear();
        result = readFilePieces(path, cap, [&out](const char* data, std::size_t count) {
            const auto* first = reinterpret_cast<const typename Bytes::value_type*>(data);
            out.insert(out.end(), first, first + count);
        });
        std::error_code ec;
        if (result != FileRead::Failed || !std::filesystem::is_regular_file(path, ec)) break;
    }
    if (result != FileRead::Ok) out.clear();
    return result;
}

} // namespace pom2

#endif // POM2_READ_WHOLE_FILE_H
