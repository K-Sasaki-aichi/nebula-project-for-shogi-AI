#include "book_old.h"

#include <algorithm>
#include <fstream>
#include <iostream>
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

nshogi::core::Move32 findBookMove(const nshogi::core::State& current_state)
{
    const uint64_t hash = current_state.getHash();
    const auto it = std::lower_bound(
        g_loaded_book.begin(), g_loaded_book.end(), hash,
        [](const BookEntry& entry, uint64_t value)
        {
            return entry.hash < value;
        });

    if (it != g_loaded_book.end() && it->hash == hash)
    {
        return it->move;
    }
    return nshogi::core::Move32::MoveNone();
}
