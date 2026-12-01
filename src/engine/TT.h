#pragma once
#include <atomic>
#include <memory>
#include <cstdint>
#include <vector>
#include <cstring>
#include "TTentry.h"

#include <mutex>

namespace engine
{

    // 共有テーブルに保存するスレッドセーフなエントリ
    struct alignas(16) TTSlot
    {
        std::atomic<uint32_t> key{0};
        std::atomic<uint32_t> move{0};
        std::atomic<int16_t> score{0};
        std::atomic<int16_t> eval{0};
        std::atomic<uint8_t> depth{0};
        std::atomic<uint8_t> age{0};
        std::atomic<uint8_t> bound{BOUND_NONE};
        std::atomic<uint8_t> sequence{0}; // Odd while a writer owns the slot.
    };
    class TranspositionTable
    {
    private:
        std::unique_ptr<TTSlot[]> table;
        uint64_t mask = 0;

    public:
        TranspositionTable()
        {
            resize(256);
        }

        void resize(size_t size_mb)
        {
            size_t num_entries = (size_mb * 1024ULL * 1024ULL) / sizeof(TTSlot);

            size_t p2 = 1;
            while (p2 * 2 <= num_entries)
                p2 <<= 1;

            table = std::make_unique<TTSlot[]>(p2);
            mask = p2 - 1;
        }

        int hashFull() const
        {
            size_t valid_entries = 0;
            size_t total_entries = mask + 1;
            
            // 全数走査すると重いため、サンプリング（先頭から1000スロットなど）または全数チェック
            // 高速化のため、一定の間隔でサンプリングして計算することも可能です
            size_t sample_size = std::min(total_entries, size_t(1000));
            for (size_t i = 0; i < sample_size; ++i)
            {
                if (table[i].key.load(std::memory_order_relaxed) != 0)
                {
                    valid_entries++;
                }
            }
            return static_cast<int>((valid_entries * 1000) / sample_size);
        }

        void clear()
        {
            const size_t total_entries = mask + 1;
            for (size_t i = 0; i < total_entries; ++i)
            {
                table[i].key.store(0, std::memory_order_relaxed);
                table[i].move.store(0, std::memory_order_relaxed);
                table[i].score.store(0, std::memory_order_relaxed);
                table[i].eval.store(0, std::memory_order_relaxed);
                table[i].depth.store(0, std::memory_order_relaxed);
                table[i].age.store(0, std::memory_order_relaxed);
                table[i].bound.store(BOUND_NONE, std::memory_order_relaxed);
                table[i].sequence.store(0, std::memory_order_relaxed);
            }
        }

        // 多分使ってないのでコメントアウトしてもよいはず。
        //ダメだったら教えてください。
        // inline TTEntry *probe(uint64_t hash)
        // {
        //     return &table[hash & mask];
        // }

        inline bool read(uint64_t hash, TTEntry &out) const
        {
            const TTSlot &entry = table[hash & mask];

            uint32_t key = static_cast<uint32_t>(hash >> 32);

            const uint8_t seq1 = entry.sequence.load(std::memory_order_seq_cst);
            if (seq1 & 1)
                return false;

            uint32_t k1 = entry.key.load(std::memory_order_relaxed);

            if (k1 != key)
                return false;

            // 各フィールドをatomicで読み込む
            out.key = k1;
            out.move = nshogi::core::Move32::fromValue(
                entry.move.load(std::memory_order_relaxed));
            out.score =
                entry.score.load(std::memory_order_relaxed);
            out.eval =
                entry.eval.load(std::memory_order_relaxed);
            out.depth =
                entry.depth.load(std::memory_order_relaxed);
            out.age =
                entry.age.load(std::memory_order_relaxed);
            out.bound =
                entry.bound.load(std::memory_order_relaxed);

            const uint8_t seq2 = entry.sequence.load(std::memory_order_seq_cst);

            return seq1 == seq2 && !(seq2 & 1);
        }

        inline void store(uint64_t hash,
                          nshogi::core::Move32 move,
                          int16_t score,
                          int16_t eval,
                          int8_t depth,
                          Bound bound,
                          uint8_t age)
        {
            TTSlot &entry = table[hash & mask];
            uint32_t key = static_cast<uint32_t>(hash >> 32);

            uint8_t seq = entry.sequence.load(std::memory_order_relaxed);
            while (true)
            {
                if (seq & 1)
                {
                    seq = entry.sequence.load(std::memory_order_relaxed);
                    continue;
                }

                if (entry.sequence.compare_exchange_weak(
                        seq, static_cast<uint8_t>(seq + 1),
                        std::memory_order_seq_cst,
                        std::memory_order_relaxed))
                    break;
            }

            bool replace = false;

            const uint32_t old_key =
                entry.key.load(std::memory_order_relaxed);
            const uint8_t old_depth =
                entry.depth.load(std::memory_order_relaxed);
            const uint8_t old_age =
                entry.age.load(std::memory_order_relaxed);

            if (old_key == key)
            {
                // 【同じ局面の場合】
                // 今の探索の方が深い（または同じ）、あるいは同じ深さでもより正確なBoundなら上書き
                if (depth > old_depth || (depth == old_depth && bound == BOUND_EXACT))
                {
                    replace = true;
                }
            }
            else
            {
                // 【違う局面（ハッシュ衝突）の場合】
                // 1. TTのデータが「前の手番（古いAge）」のものなら、価値が低いので上書き
                if (old_age != age){
                    replace = true;
                }
                // 2. 同じ手番の探索中なら、深さを比較して「今の探索の方が深い（価値が高い）」場合のみ上書き
                else if (depth >= old_depth){
                    replace = true;
                }
            }

            if (!replace)
            {
                entry.sequence.store(static_cast<uint8_t>(seq + 2),
                                     std::memory_order_seq_cst);
                return;
            }

            entry.move.store(
                move.value(), std::memory_order_relaxed);
            entry.score.store(
                score, std::memory_order_relaxed);
            entry.eval.store(
                eval, std::memory_order_relaxed);
            entry.depth.store(
                static_cast<uint8_t>(depth),
                std::memory_order_relaxed);
            entry.age.store(
                age, std::memory_order_relaxed);
            entry.bound.store(
                static_cast<uint8_t>(bound),
                std::memory_order_relaxed);
                
            entry.key.store(
                key, std::memory_order_relaxed);
            entry.sequence.store(static_cast<uint8_t>(seq + 2),
                                 std::memory_order_seq_cst);
        }
    };

    extern TranspositionTable TT;

} // namespace engine
