#include "book.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace
{
    static_assert(sizeof(BookEntry) == sizeof(uint64_t) +
                                           sizeof(nshogi::core::Move32) +
                                           sizeof(uint32_t));
    static_assert(std::is_trivially_copyable_v<BookEntry>);

    std::vector<BookEntry> g_loaded_book;

    std::mt19937_64& rng()
    {
        thread_local std::mt19937_64 engine(std::random_device{}());
        return engine;
    }

    template <typename Iter>
    Iter findBestEntry(Iter first, Iter last)
    {
        Iter best = first;
        for (Iter it = std::next(first); it != last; ++it)
        {
            if (it->count > best->count)
            {
                best = it;
            }
        }
        return best;
    }

    template <typename Iter>
    nshogi::core::Move32 pickWeightedMove(Iter first, Iter last)
    {
        uint64_t total_weight = 0;
        for (Iter it = first; it != last; ++it)
        {
            total_weight += static_cast<uint64_t>(it->count);
        }

        if (total_weight == 0)
        {
            const auto count =
                static_cast<std::size_t>(std::distance(first, last));
            std::uniform_int_distribution<std::size_t> dist(0, count - 1);
            return (first + static_cast<std::ptrdiff_t>(dist(rng())))->move;
        }

        std::uniform_int_distribution<uint64_t> dist(0, total_weight - 1);
        uint64_t pick = dist(rng());

        for (Iter it = first; it != last; ++it)
        {
            const uint64_t w = static_cast<uint64_t>(it->count);
            if (pick < w)
            {
                return it->move;
            }
            pick -= w;
        }

        return std::prev(last)->move;
    }
}

void loadBook(const std::string& filename)
{
    std::ifstream input(filename, std::ios::binary | std::ios::ate);
    if (!input)
    {
        throw std::runtime_error("cannot open book file: " + filename);
    }

    const std::streamoff file_size = input.tellg();
    if (file_size < 0 ||
        file_size % static_cast<std::streamoff>(sizeof(BookEntry)) != 0)
    {
        throw std::runtime_error("invalid book file size: " + filename);
    }

    std::vector<BookEntry> book(
        static_cast<std::size_t>(file_size / sizeof(BookEntry)));
    input.seekg(0, std::ios::beg);
    if (!book.empty() &&
        !input.read(reinterpret_cast<char*>(book.data()),
                    static_cast<std::streamsize>(file_size)))
    {
        throw std::runtime_error("failed to read book file: " + filename);
    }

    if (!std::is_sorted(book.begin(), book.end(),
                        [](const BookEntry& lhs, const BookEntry& rhs)
                        {
                            return lhs.hash < rhs.hash;
                        }))
    {
        throw std::runtime_error("book entries are not sorted by hash: " +
                                 filename);
    }

    g_loaded_book.swap(book);
    std::cout << "info string book loaded: " << g_loaded_book.size()
              << " entries." << std::endl;
}

// top_rate: 0.0 で通常の重み付き確率選択、1.0 で常に最大 count（一番の勝率）の手を選択
nshogi::core::Move32 findBookMove(const nshogi::core::State& current_state,
                                  double top_rate)
{
    const uint64_t hash = current_state.getHash();

    const auto first = std::lower_bound(
        g_loaded_book.begin(), g_loaded_book.end(), hash,
        [](const BookEntry& entry, uint64_t value)
        {
            return entry.hash < value;
        });
    const auto last = std::upper_bound(
        first, g_loaded_book.end(), hash,
        [](uint64_t value, const BookEntry& entry)
        {
            return value < entry.hash;
        });

    if (first == last)
    {
        return nshogi::core::Move32::MoveNone();
    }

    const double clamped_top_rate = std::clamp(top_rate, 0.0, 1.0);

    if (clamped_top_rate >= 1.0)
    {
        return findBestEntry(first, last)->move;
    }

    if (clamped_top_rate > 0.0)
    {
        std::uniform_real_distribution<double> prob_dist(0.0, 1.0);
        if (prob_dist(rng()) < clamped_top_rate)
        {
            return findBestEntry(first, last)->move;
        }
    }

    return pickWeightedMove(first, last);
}