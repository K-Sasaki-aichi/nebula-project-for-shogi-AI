#include "book.h"
#include "../nshogi/src/core/types.h"
#include <vector>
#include <fstream>
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <random>


// ファイル内だけで使うグローバル変数
static std::vector<BookEntry> g_loaded_book;

namespace
{
    using LegacyHashTable =
        std::array<std::array<std::array<uint64_t, nshogi::core::NumSquares>,
                              nshogi::core::NumPieceType>,
                   nshogi::core::NumColors>;

    uint64_t getLegacyBookHash(const nshogi::core::Position& position)
    {
        static const LegacyHashTable keys = [] {
            LegacyHashTable table{};
            std::ranlux48 rng(20230622);
            for (nshogi::core::Color color : nshogi::core::Colors)
            {
                for (nshogi::core::PieceTypeKind type : nshogi::core::PieceTypes)
                {
                    for (nshogi::core::Square square : nshogi::core::Squares)
                    {
                        table[color][type][square] =
                            static_cast<uint64_t>(rng()) << 1;
                    }
                }
            }
            return table;
        }();

        uint64_t hash = 0;
        for (nshogi::core::Square square : nshogi::core::Squares)
        {
            const auto piece = position.pieceOn(square);
            if (piece != nshogi::core::PK_Empty)
            {
                hash ^= keys[nshogi::core::getColor(piece)]
                           [nshogi::core::getPieceType(piece)][square];
            }
        }

        if (position.sideToMove() == nshogi::core::White)
        {
            hash ^= 1;
        }

        hash ^= (static_cast<uint64_t>(position.getStand<nshogi::core::Black>()) << 33) ^
                (static_cast<uint64_t>(position.getStand<nshogi::core::White>()) << 1);
        return hash;
    }

    nshogi::core::Move32 findBookMoveByHash(uint64_t hash)
    {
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
}

// 起動時に1回だけ呼ぶ
void loadBook(const std::string& filename = "book/book2.bin") {
    std::ifstream ifs(filename, std::ios::binary);
    if (!ifs) {
        // デバッグ用にファイルがない場合はメッセージを出す
        std::cout << "info string book file not found: " << filename << std::endl;
        return;
    }

    g_loaded_book.clear();
    BookEntry entry;
    while (ifs.read(reinterpret_cast<char*>(&entry.hash), sizeof(entry.hash))) {
        ifs.read(reinterpret_cast<char*>(&entry.move), sizeof(entry.move));
        ifs.read(reinterpret_cast<char*>(&entry.count), sizeof(entry.count));
        g_loaded_book.push_back(entry);
    }
    
    // 二分探索のためにソート
    std::sort(g_loaded_book.begin(), g_loaded_book.end(), [](const BookEntry& a, const BookEntry& b) {
        return a.hash < b.hash;
    });

    std::cout << "info string book loaded: " << g_loaded_book.size() << " entries." << std::endl;
}

// 旧定跡はnshogiのranlux48ハッシュで生成されているため、現行ハッシュも試した後に互換キーで検索する。
nshogi::core::Move32 findBookMove(const nshogi::core::State& current_state) {
    auto move = findBookMoveByHash(current_state.getHash());
    if (!move.isNone())
    {
        return move;
    }
    return findBookMoveByHash(getLegacyBookHash(current_state.getPosition()));
}