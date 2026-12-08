// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// SevenZipArchive — see SevenZipArchive.h.

// The SDK's names, renamed as its objects were compiled (cmake/Pom2Lzma.cmake):
// first, before any SDK header.
#include "third_party/lzma/Pom2LzmaPrefix.h"

#include "SevenZipArchive.h"

#include "third_party/lzma/7z.h"
#include "third_party/lzma/7zCrc.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace pom2 {

namespace {

// [B] 7-Zip 24.09 DOC/7zFormat.txt, "SignatureHeader": '7' 'z' BC AF 27 1C,
// then the format version.
constexpr std::uint8_t kSignature[6] = { '7', 'z', 0xBC, 0xAF, 0x27, 0x1C };

// The most the decoder's own state may take (a PPMd model): above 7-Zip's
// largest preset (-mx9, 192 MB), far below a hostile header's 4 GiB.
constexpr std::size_t kMaxModelBytes = std::size_t{256} << 20;

// The SDK's input: the archive in memory, behind its ISeekInStream.
struct MemoryStream {
    ISeekInStream vt;
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;
};

SRes memoryRead(ISeekInStreamPtr pp, void* buf, size_t* size)
{
    // vt is the first member: the SDK hands back the address it was given.
    auto* p = reinterpret_cast<MemoryStream*>(const_cast<ISeekInStream*>(pp));
    const std::size_t n = std::min(*size, p->size - p->pos);
    if (n) std::memcpy(buf, p->data + p->pos, n);
    p->pos += n;
    *size = n;
    return SZ_OK;
}

SRes memorySeek(ISeekInStreamPtr pp, Int64* pos, ESzSeek origin)
{
    auto* p = reinterpret_cast<MemoryStream*>(const_cast<ISeekInStream*>(pp));
    const Int64 base = origin == SZ_SEEK_SET ? 0
                     : origin == SZ_SEEK_CUR ? static_cast<Int64>(p->pos)
                                             : static_cast<Int64>(p->size);
    // A header offset is a 64-bit field the archive chose: no overflow here.
    if ((*pos > 0 && base > INT64_MAX - *pos) || base + *pos < 0
            || static_cast<std::uint64_t>(base + *pos) > p->size)
        return SZ_ERROR_READ;
    p->pos = static_cast<std::size_t>(base + *pos);
    *pos = static_cast<Int64>(p->pos);
    return SZ_OK;
}

// The SDK's allocator, with a ceiling: an allocation the archive asks for
// (a solid block, a PPMd model, an encoded header) above it fails, and the
// SDK reports SZ_ERROR_MEM instead of the process paging out.
//
// `cap` bounds ONE allocation. While the directory is being read
// (SzArEx_Open) a second bound applies to their SUM: the SDK sizes four
// per-file arrays by the header's file count before open() can check that
// count, so a 716-byte archive naming 32 million empty files took about
// 530 MB and was only then refused as "too many files" (bug hunt
// 2026-12-08, reproduced). Counted cumulatively, frees ignored: simple, and
// the budget is far above what a directory of `maxEntries` files needs.
struct CappedAlloc {
    ISzAlloc vt;
    std::size_t cap = 0;
    bool opening = false;
    mutable std::size_t opened = 0;
    std::size_t openBudget = 0;
};

constexpr std::size_t kOpenBudgetBytes = std::size_t{64} << 20;

void* cappedAlloc(ISzAllocPtr pp, size_t size)
{
    const auto* p = reinterpret_cast<const CappedAlloc*>(pp);
    if (size == 0 || size > p->cap) return nullptr;
    if (p->opening) {
        if (p->opened >= p->openBudget || size > p->openBudget - p->opened) return nullptr;
        p->opened += size;
    }
    return std::malloc(size);
}

void cappedFree(ISzAllocPtr, void* address)
{
    std::free(address);
}

const char* describe(SRes r)
{
    switch (r) {
    case SZ_ERROR_UNSUPPORTED: return "packed with a method POM2 cannot unpack (encrypted, or Deflate / BZip2)";
    case SZ_ERROR_CRC:         return "a member fails its CRC (the archive is damaged)";
    case SZ_ERROR_MEM:         return "it needs more memory to unpack than POM2 allows";
    case SZ_ERROR_INPUT_EOF:   return "the archive is truncated";
    case SZ_ERROR_NO_ARCHIVE:  return "not a 7z archive";
    case SZ_ERROR_ARCHIVE:     return "the archive's directory is damaged";
    default:                   return "the archive is damaged";
    }
}

void appendUtf8(std::string& out, std::uint32_t c)
{
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

// A 7z name is UTF-16 (7zFormat.txt, kName). A lone surrogate becomes
// U+FFFD: a name is never invalid UTF-8 on the way to the file system.
std::string utf16ToUtf8(const std::vector<UInt16>& w)
{
    std::string out;
    for (std::size_t i = 0; i < w.size() && w[i]; ++i) {
        std::uint32_t c = w[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < w.size() && w[i + 1] >= 0xDC00 && w[i + 1] < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + (w[++i] - 0xDC00u);
        else if (c >= 0xD800 && c < 0xE000)
            c = 0xFFFD;
        appendUtf8(out, c);
    }
    return out;
}

} // namespace

bool isSevenZip(const std::vector<std::uint8_t>& head)
{
    return head.size() >= sizeof kSignature && std::equal(std::begin(kSignature), std::end(kSignature), head.begin());
}

struct SevenZipArchive::Impl {
    MemoryStream stream;
    CLookToRead2 look{};
    std::vector<Byte> lookBuffer = std::vector<Byte>(1u << 16);
    CappedAlloc alloc{};
    CSzArEx db{};
    // The SDK's solid-block cache (7z.h, SzArEx_Extract).
    UInt32 blockIndex = 0xFFFFFFFFu;
    Byte* outBuffer = nullptr;
    size_t outBufferSize = 0;
    // Every decode, counted against the reader's ceiling (SevenZipArchive.h).
    std::uint64_t decoded = 0;
    std::uint64_t decodeLimit = 0;
    std::vector<SRes> failedBlocks;   // by block: SZ_OK, or how its decode failed

    void flush()
    {
        ISzAlloc_Free(&alloc.vt, outBuffer);
        outBuffer = nullptr;
        outBufferSize = 0;
        blockIndex = 0xFFFFFFFFu;
    }

    // Block `block` decoded into a buffer of its own, which becomes the
    // cache only once the decode succeeded: a failed one leaves no half-
    // written block behind for the next member to be read from. The SDK's
    // SzArEx_Extract does the same work (7zArcIn.c) but records the block as
    // cached before decoding it, and then a CRC failure of one member could
    // not be told from a damaged block. The previous block goes first, as
    // there: one block in memory. Counted once the buffer is had.
    SRes decode(UInt32 block, std::size_t size)
    {
        flush();
        auto* buffer = static_cast<Byte*>(ISzAlloc_Alloc(&alloc.vt, size));
        if (buffer == nullptr) return SZ_ERROR_MEM;
        decoded += size;
        const SRes r = SzAr_DecodeFolder(&db.db, block, &look.vt, db.dataPos, buffer, size, &alloc.vt);
        if (r != SZ_OK) {
            ISzAlloc_Free(&alloc.vt, buffer);
            return r;
        }
        outBuffer = buffer;
        outBufferSize = size;
        blockIndex = block;
        return SZ_OK;
    }

    // Entry `index` out of its block's decoded bytes, checked against its
    // own CRC: the rest of SzArEx_Extract (7zArcIn.c), positions and all.
    bool member(std::uint32_t block, const Byte* bytes, std::size_t size, std::size_t index,
                std::vector<std::uint8_t>& out, std::string& err, std::size_t maxBytes,
                const std::string& name) const
    {
        const UInt64 first = db.UnpackPositions[db.FolderToFile[block]];
        const UInt64 at = db.UnpackPositions[index], end = db.UnpackPositions[index + 1];
        if (at < first || end < at || at - first > size || end - at > size - (at - first)) {
            err = describe(SZ_ERROR_FAIL);
            return false;
        }
        const std::size_t offset = static_cast<std::size_t>(at - first);
        const std::size_t length = static_cast<std::size_t>(end - at);
        if (length > maxBytes) { err = name + " is too large"; return false; }
        if (SzBitWithVals_Check(&db.CRCs, index) && CrcCalc(bytes + offset, length) != db.CRCs.Vals[index]) {
            err = describe(SZ_ERROR_CRC);
            return false;
        }
        out.assign(bytes + offset, bytes + offset + length);
        return true;
    }

    Impl() { SzArEx_Init(&db); }
    ~Impl()
    {
        ISzAlloc_Free(&alloc.vt, outBuffer);
        SzArEx_Free(&db, &alloc.vt);   // safe on a database never read: SzArEx_Init'ed
    }
};

SevenZipArchive::SevenZipArchive() = default;
SevenZipArchive::~SevenZipArchive() = default;

bool SevenZipArchive::open(const std::vector<std::uint8_t>& bytes, std::string& err,
                           std::size_t maxFolderBytes, std::size_t maxEntries)
{
    impl_.reset();
    entries_.clear();
    if (!isSevenZip(bytes)) { err = "not a 7z archive"; return false; }

    static std::once_flag crcTable;
    std::call_once(crcTable, [] { CrcGenerateTable(); });

    auto s = std::make_unique<Impl>();
    s->stream.vt.Read = memoryRead;
    s->stream.vt.Seek = memorySeek;
    s->stream.data = bytes.data();
    s->stream.size = bytes.size();
    s->alloc.vt.Alloc = cappedAlloc;
    s->alloc.vt.Free = cappedFree;
    // The block itself (checked against maxFolderBytes below, before any
    // decoding), and the decoder's state beside it. A PPMd model is sized by
    // the archive's header, not by the block: libarchive asks for 16 MiB to
    // pack 5 bytes, 7-Zip's own -mx9 for 192 MB. The ceiling is the larger
    // of the two, so a header naming a 4 GiB model is still refused.
    s->alloc.cap = std::max(maxFolderBytes + (std::size_t{1} << 20), kMaxModelBytes);
    s->decodeLimit = maxFolderBytes;
    LookToRead2_CreateVTable(&s->look, False);
    s->look.buf = s->lookBuffer.data();
    s->look.bufSize = s->lookBuffer.size();
    s->look.realStream = &s->stream.vt;
    LookToRead2_INIT(&s->look)

    s->alloc.opening = true;
    s->alloc.opened = 0;
    s->alloc.openBudget = kOpenBudgetBytes;
    const SRes r = SzArEx_Open(&s->db, &s->look.vt, &s->alloc.vt, &s->alloc.vt);
    s->alloc.opening = false;
    if (r != SZ_OK) {
        // Before any member is read, a CRC that fails is the header's.
        err = r == SZ_ERROR_CRC ? "the archive's directory fails its CRC (the archive is damaged)" : describe(r);
        return false;
    }

    if (s->db.NumFiles > maxEntries) { err = "the archive holds too many files"; return false; }
    for (UInt32 f = 0; f < s->db.db.NumFolders; ++f) {
        if (SzAr_GetFolderUnpackSize(&s->db.db, f) > maxFolderBytes) {
            err = "the archive unpacks to more than POM2 allows";
            return false;
        }
    }

    s->failedBlocks.assign(s->db.db.NumFolders, SZ_OK);

    std::vector<UInt16> name;
    entries_.reserve(s->db.NumFiles);
    for (UInt32 i = 0; i < s->db.NumFiles; ++i) {
        const size_t length = SzArEx_GetFileNameUtf16(&s->db, i, nullptr);
        name.assign(length, 0);
        if (length) SzArEx_GetFileNameUtf16(&s->db, i, name.data());
        Entry e;
        e.name = utf16ToUtf8(name);
        std::replace(e.name.begin(), e.name.end(), '\\', '/');
        e.directory = SzArEx_IsDir(&s->db, i);
        e.size = e.directory ? 0 : SzArEx_GetFileSize(&s->db, i);
        // (UInt32)-1 for an entry with no stream (7zArcIn.c fills it so). An
        // empty file between two members of a block takes that block's index
        // there; it has no bytes to read all the same, so no block either.
        if (const UInt32 folder = s->db.FileToFolder[i]; folder < s->db.db.NumFolders && e.size != 0) {
            e.block = folder;
            e.blockBytes = SzAr_GetFolderUnpackSize(&s->db.db, folder);
        }
        entries_.push_back(std::move(e));
    }
    impl_ = std::move(s);
    return true;
}

bool SevenZipArchive::extract(std::size_t index, std::vector<std::uint8_t>& out, std::string& err,
                              std::size_t maxBytes, bool* unsupported)
{
    out.clear();
    if (unsupported) *unsupported = false;
    if (!impl_ || index >= entries_.size()) { err = "no such member in the archive"; return false; }
    const Entry& entry = entries_[index];
    // Nothing to read, and the SDK is not asked: for an entry outside every
    // block it frees the cached one (7zArcIn.c, SzArEx_Extract), so an empty
    // file listed between two reads of one block made the second decode it
    // all again.
    if (entry.directory || entry.block == kNoBlock) return true;
    if (entry.size > maxBytes) { err = entry.name + " is too large"; return false; }
    Impl& s = *impl_;
    // A block that failed to decode fails again: refused as it failed, and
    // not decoded and counted once more — counted, a damaged block of a few
    // members could spend the reader's whole ceiling, every other block then
    // refused as more than POM2 allows, and a block this decoder cannot
    // unpack was reported so where the truth is "unsupported". Lack of
    // memory is not recorded: another try may find it.
    if (const SRes failed = s.failedBlocks[entry.block]; failed != SZ_OK) {
        if (unsupported) *unsupported = failed == SZ_ERROR_UNSUPPORTED;
        err = describe(failed);
        return false;
    }
    // The block is decoded again whenever the cache is not this block's:
    // that is the work counted, every time, before it is done.
    if (s.outBuffer == nullptr || s.blockIndex != entry.block) {
        if (entry.blockBytes > s.decodeLimit - std::min(s.decoded, s.decodeLimit)) {
            err = "the archive unpacks to more than POM2 allows";
            return false;
        }
        // At most decodeLimit (open() refused a larger block): a size_t.
        const SRes r = s.decode(entry.block, static_cast<std::size_t>(entry.blockBytes));
        if (r != SZ_OK) {
            if (r != SZ_ERROR_MEM) s.failedBlocks[entry.block] = r;
            if (unsupported) *unsupported = r == SZ_ERROR_UNSUPPORTED;
            err = describe(r);
            return false;
        }
    }
    // A member that fails its own CRC leaves the block decoded: the block
    // passed its decode, and its other members are good.
    return s.member(entry.block, s.outBuffer, s.outBufferSize, index, out, err, maxBytes, entry.name);
}

SevenZipArchive::Block::~Block()
{
    std::free(bytes_);   // allocated by cappedAlloc
}

std::shared_ptr<const SevenZipArchive::Block> SevenZipArchive::takeBlock()
{
    if (!impl_ || impl_->outBuffer == nullptr) return nullptr;
    std::shared_ptr<Block> block(new Block);
    block->block_ = impl_->blockIndex;
    block->bytes_ = impl_->outBuffer;
    block->size_ = impl_->outBufferSize;
    impl_->outBuffer = nullptr;   // not freed: the handle owns it now
    impl_->outBufferSize = 0;
    impl_->blockIndex = 0xFFFFFFFFu;
    return block;
}

bool SevenZipArchive::extract(const Block& from, std::size_t index, std::vector<std::uint8_t>& out,
                              std::string& err, std::size_t maxBytes) const
{
    out.clear();
    if (!impl_ || index >= entries_.size()) { err = "no such member in the archive"; return false; }
    const Entry& entry = entries_[index];
    if (entry.directory || entry.block == kNoBlock) return true;
    if (entry.block != from.block_ || from.bytes_ == nullptr) {
        err = entry.name + " is not in that block";
        return false;
    }
    if (entry.size > maxBytes) { err = entry.name + " is too large"; return false; }
    return impl_->member(entry.block, from.bytes_, from.size_, index, out, err, maxBytes, entry.name);
}

std::uint64_t SevenZipArchive::decodedBytes() const
{
    return impl_ ? impl_->decoded : 0;
}

std::uint64_t SevenZipArchive::decodeLimit() const
{
    return impl_ ? impl_->decodeLimit : 0;
}

std::uint32_t SevenZipArchive::cachedBlock() const
{
    return impl_ && impl_->outBuffer ? impl_->blockIndex : kNoBlock;
}

}  // namespace pom2
