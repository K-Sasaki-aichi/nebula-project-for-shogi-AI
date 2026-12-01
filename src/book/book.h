#pragma once

#include "../nshogi/src/core/state.h"
#include "../nshogi/src/core/types.h"
#include <string>
#include <cstdint>

// nebula独自の定跡形式。

/**
 * @brief 定跡データのエントリ構造体
 */
struct BookEntry {
    uint64_t hash;          // 局面のハッシュ値
    nshogi::core::Move32 move; // 指し手
    uint32_t count;         // 出現回数
};

/**
 * @brief 定跡ファイルをバイナリ形式で読み込みます
 * @param filename 読み込むファイルパス
 */
void loadBook(const std::string& filename);

/**
 * @brief 現在の局面に合致する定跡手を探します
 * @param current_state 現在の局面
 * @return 合致する指し手。見つからない場合は Move32() (isNone() == true) を返します
 */
nshogi::core::Move32 findBookMove(const nshogi::core::State& current_state,
                                  double top_rate = 0.0);