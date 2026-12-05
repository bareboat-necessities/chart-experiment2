#include "cache.hpp"

#include <openssl/evp.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cmath>
#include <fstream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <type_traits>

namespace fs = std::filesystem;

namespace chart {
namespace {

constexpr std::array<char, 8> magic{'C', 'H', 'A', 'R', 'T', '2', '\0', '\3'};
using Checksum = std::array<unsigned char, 32>;
constexpr std::uint64_t max_cache_bytes = 512ULL * 1024 * 1024;
constexpr std::uint64_t header_bytes = magic.size() + sizeof(ChartBounds) + 3 * sizeof(std::uint64_t);
static_assert(std::endian::native == std::endian::little);
static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == 4);
static_assert(sizeof(ChartBounds) == 16 && sizeof(ChartVertex) == 12 && sizeof(SymbolInstance) == 52);

class Digest {
public:
    Digest() : context_(EVP_MD_CTX_new(), EVP_MD_CTX_free) {
        if (!context_ || EVP_DigestInit_ex(context_.get(), EVP_sha256(), nullptr) != 1) {
            throw std::runtime_error("cannot initialize SHA-256");
        }
    }

    void append(const void* bytes, std::size_t size) {
        if (EVP_DigestUpdate(context_.get(), bytes, size) != 1) {
            throw std::runtime_error("cannot update SHA-256");
        }
    }

    void append(std::string_view text) {
        const auto size = static_cast<std::uint64_t>(text.size());
        append(&size, sizeof(size));
        append(text.data(), text.size());
    }

    Checksum finish() {
        Checksum bytes{};
        unsigned size{};
        if (EVP_DigestFinal_ex(context_.get(), bytes.data(), &size) != 1 || size != bytes.size()) {
            throw std::runtime_error("cannot finalize SHA-256");
        }
        return bytes;
    }

private:
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context_;
};

std::string hex_digest(const Checksum& bytes) {
    constexpr std::string_view hex = "0123456789abcdef";
    std::string key;
    key.reserve(bytes.size() * 2);
    for (const auto b : bytes) {
        key.push_back(hex[b >> 4U]);
        key.push_back(hex[b & 0x0fU]);
    }
    return key;
}

Checksum scene_checksum(const RenderScene& scene) {
    Digest digest;
    digest.append(&scene.bounds, sizeof(scene.bounds));
    const auto append = [&digest]<typename T>(const std::vector<T>& values) {
        const auto count = static_cast<std::uint64_t>(values.size());
        digest.append(&count, sizeof(count));
        if (count) {
            digest.append(values.data(), sizeof(T) * count);
        }
    };
    append(scene.triangles);
    append(scene.lines);
    append(scene.symbols);
    return digest.finish();
}

bool is_cell_record(const fs::path& file, const fs::path& stem) {
    const auto extension = file.extension().string();
    return file.stem() == stem && extension.size() == 4 &&
           std::all_of(extension.begin() + 1, extension.end(), [](char c) { return c >= '0' && c <= '9'; });
}

template <typename T>
void write(std::ostream& out, const T* values, std::size_t count = 1) {
    static_assert(std::is_trivially_copyable_v<T>);
    if (count != 0) {
        out.write(reinterpret_cast<const char*>(values), static_cast<std::streamsize>(sizeof(T) * count));
    }
}

template <typename T>
bool read(std::istream& in, T* values, std::size_t count = 1) {
    static_assert(std::is_trivially_copyable_v<T>);
    return count == 0 || static_cast<bool>(in.read(reinterpret_cast<char*>(values),
                                                    static_cast<std::streamsize>(sizeof(T) * count)));
}

bool valid_bounds(const ChartBounds& bounds) {
    return std::isfinite(bounds.min_x) && std::isfinite(bounds.min_y) &&
           std::isfinite(bounds.max_x) && std::isfinite(bounds.max_y) &&
           bounds.max_x > bounds.min_x && bounds.max_y > bounds.min_y;
}

std::optional<std::uint64_t> scene_byte_count(const std::array<std::uint64_t, 3>& counts) {
    constexpr std::array<std::uint64_t, 3> strides{sizeof(ChartVertex), sizeof(ChartVertex), sizeof(SymbolInstance)};
    if (counts[0] % 3 != 0 || counts[1] % 2 != 0) {
        return std::nullopt;
    }
    auto size = header_bytes + sizeof(Checksum);
    for (std::size_t i = 0; i < counts.size(); ++i) {
        if (counts[i] > (max_cache_bytes - size) / strides[i]) {
            return std::nullopt;
        }
        size += counts[i] * strides[i];
    }
    return size;
}

void hash_cell(Digest& digest, const fs::path& cell) {
    std::vector<fs::path> records;
    const auto directory = cell.has_parent_path() ? cell.parent_path() : fs::path{"."};
    const auto stem = cell.stem();
    for (const auto& entry : fs::directory_iterator(directory)) {
        if (is_cell_record(entry.path(), stem) && entry.is_regular_file()) {
            records.push_back(entry.path());
        }
    }
    std::sort(records.begin(), records.end());
    if (records.empty() || records.front().filename() != cell.filename()) {
        throw std::runtime_error("cannot locate S-57 base cell " + cell.string());
    }

    const auto record_count = static_cast<std::uint64_t>(records.size());
    digest.append(&record_count, sizeof(record_count));
    std::array<char, 64 * 1024> buffer{};
    for (const auto& record : records) {
        digest.append(record.filename().string());
        const auto size = static_cast<std::uint64_t>(fs::file_size(record));
        digest.append(&size, sizeof(size));
        std::ifstream file(record, std::ios::binary);
        std::uint64_t read_bytes{};
        while (file.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || file.gcount() > 0) {
            const auto count = static_cast<std::size_t>(file.gcount());
            digest.append(buffer.data(), count);
            read_bytes += count;
        }
        if (!file.eof() || file.bad() || size != read_bytes) {
            throw std::runtime_error("S-57 record changed or could not be read: " + record.string());
        }
    }
}

} // namespace

std::string scene_cache_key(std::span<const fs::path> cells, std::string_view portrayal_version) {
    Digest digest;
    digest.append(magic.data(), magic.size());
    digest.append(portrayal_version);
    const auto cell_count = static_cast<std::uint64_t>(cells.size());
    digest.append(&cell_count, sizeof(cell_count));
    for (const auto& cell : cells) {
        hash_cell(digest, cell);
    }
    return hex_digest(digest.finish());
}

std::optional<RenderScene> read_scene_cache(const fs::path& file) {
    std::error_code error;
    const auto bytes = fs::file_size(file, error);
    if (error || bytes < header_bytes + sizeof(Checksum) || bytes > max_cache_bytes) {
        return std::nullopt;
    }
    std::ifstream in(file, std::ios::binary);
    std::array<char, magic.size()> signature{};
    std::array<std::uint64_t, 3> counts{};
    RenderScene scene;
    if (!read(in, signature.data(), signature.size()) || signature != magic ||
        !read(in, &scene.bounds) || !valid_bounds(scene.bounds) || !read(in, counts.data(), counts.size()) ||
        scene_byte_count(counts) != bytes) {
        return std::nullopt;
    }

    scene.triangles.resize(counts[0]);
    scene.lines.resize(counts[1]);
    scene.symbols.resize(counts[2]);
    Checksum checksum{};
    if (!read(in, scene.triangles.data(), scene.triangles.size()) || !read(in, scene.lines.data(), scene.lines.size()) ||
        !read(in, scene.symbols.data(), scene.symbols.size()) || !read(in, &checksum) ||
        in.peek() != std::char_traits<char>::eof() || checksum != scene_checksum(scene)) {
        return std::nullopt;
    }
    return scene;
}

void write_scene_cache(const fs::path& file, const RenderScene& scene) {
    const std::array<std::uint64_t, 3> counts{scene.triangles.size(), scene.lines.size(), scene.symbols.size()};
    if (!valid_bounds(scene.bounds) || !scene_byte_count(counts)) {
        throw std::runtime_error("chart scene exceeds its cache format limits");
    }

    fs::create_directories(file.parent_path());
    auto temporary_name = file.string() + ".XXXXXX";
    const int descriptor = mkstemp(temporary_name.data());
    if (descriptor < 0) {
        throw std::system_error(errno, std::generic_category(), "creating scene cache");
    }
    close(descriptor);
    const fs::path temporary{temporary_name};
    try {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        write(out, magic.data(), magic.size());
        write(out, &scene.bounds);
        write(out, counts.data(), counts.size());
        write(out, scene.triangles.data(), scene.triangles.size());
        write(out, scene.lines.data(), scene.lines.size());
        write(out, scene.symbols.data(), scene.symbols.size());
        const auto checksum = scene_checksum(scene);
        write(out, &checksum);
        out.close();
        fs::rename(temporary, file);
    } catch (...) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        throw;
    }
}

} // namespace chart
