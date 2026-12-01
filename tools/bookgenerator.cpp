#include "../src/nshogi/src/core/positionbuilder.h"
#include "../src/nshogi/src/core/state.h"
#include "../src/nshogi/src/core/types.h"
#include "../src/nshogi/src/io/csa.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;
using Color = nshogi::core::Color;
using Move32 = nshogi::core::Move32;

struct BookEntry {
    uint64_t hash;
    Move32 move;
    uint32_t count;
};

static_assert(sizeof(BookEntry) ==
              sizeof(uint64_t) + sizeof(Move32) + sizeof(uint32_t));
static_assert(std::is_trivially_copyable_v<BookEntry>);

namespace {

constexpr uint32_t kWinRateScale = 10000U;
constexpr std::size_t kWinRateCandidateThreshold = 4;

enum class GameResult {
    None,
    BlackWin,
    WhiteWin,
};

struct MoveStats {
    uint64_t winner_picks = 0;  // 勝った手番でその手を指した回数
    uint64_t total_picks = 0;   // 勝敗問わずその手番でその手を指した回数
};

using MoveStatsMap = std::unordered_map<uint32_t, MoveStats>;

struct MoveObservation {
    uint64_t hash;
    uint32_t move;
    uint8_t winner_picked;
};

std::string readFile(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("cannot open file");
    }

    std::string contents((std::istreambuf_iterator<char>(input)),
                         std::istreambuf_iterator<char>());
    if (input.bad()) {
        throw std::runtime_error("failed while reading file");
    }

    std::string normalized;
    normalized.reserve(contents.size());
    for (std::size_t i = 0; i < contents.size(); ++i) {
        if (contents[i] == '\r') {
            if (i + 1 < contents.size() && contents[i + 1] == '\n') {
                ++i;
            }
            normalized.push_back('\n');
        } else {
            normalized.push_back(contents[i]);
        }
    }
    return normalized;
}

GameResult parseGameResult(const std::string& csa) {
    std::string black_player;
    std::string white_player;
    std::string winner;
    std::string loser;

    const auto fieldValue = [](const std::string& line,
                               const std::string& field) {
        const auto marker = line.find(field);
        if (marker == std::string::npos) {
            return std::string{};
        }
        const auto start = line.find_first_not_of(" \t", marker + field.size());
        if (start == std::string::npos) {
            return std::string{};
        }
        const auto end = line.find_first_of(" \t", start);
        return line.substr(start, end == std::string::npos
                                      ? std::string::npos
                                      : end - start);
    };

    std::size_t line_start = 0;
    while (line_start < csa.size()) {
        const auto line_end = csa.find('\n', line_start);
        const std::string line = csa.substr(
            line_start,
            line_end == std::string::npos ? std::string::npos
                                          : line_end - line_start);

        if (line.rfind("N+", 0) == 0) {
            black_player = line.substr(2);
        } else if (line.rfind("N-", 0) == 0) {
            white_player = line.substr(2);
        } else if (line.rfind("'summary:", 0) == 0) {
            winner = fieldValue(line, "win:");
            loser = fieldValue(line, "lose:");
        }

        if (line_end == std::string::npos) {
            break;
        }
        line_start = line_end + 1;
    }

    if (!winner.empty()) {
        if (winner == black_player || winner == "black") {
            return GameResult::BlackWin;
        }
        if (winner == white_player || winner == "white") {
            return GameResult::WhiteWin;
        }
    }

    if (!loser.empty()) {
        if (loser == black_player || loser == "black") {
            return GameResult::WhiteWin;
        }
        if (loser == white_player || loser == "white") {
            return GameResult::BlackWin;
        }
    }

    return GameResult::None;
}

Color plyToColor(uint16_t ply) {
    const uint32_t side_val =
        static_cast<uint32_t>(Color::Black) + static_cast<uint32_t>(ply % 2);
    return static_cast<Color>(side_val);
}

bool isWinningSide(uint16_t ply, GameResult result) {
    const Color side = plyToColor(ply);
    if (result == GameResult::BlackWin) {
        return side == Color::Black;
    }
    if (result == GameResult::WhiteWin) {
        return side != Color::Black;
    }
    return false;
}

void addGame(const nshogi::core::State& game, GameResult result,
             std::vector<MoveObservation>& observations) {
    auto current = nshogi::core::StateBuilder::getInitialState();
    const uint16_t game_ply = game.getPly();

    for (uint16_t ply = 0; ply < game_ply; ++ply) {
        const Move32 move = game.getHistoryMove(ply);
        observations.push_back(
            {current.getHash(), move.value(),
             static_cast<uint8_t>(isWinningSide(ply, result))});
        current.doMove(move);
    }
}

uint32_t calcWinRateWeight(const MoveStats& ms) {
    if (ms.winner_picks == 0) {
        return 0U;
    }
    const double denom =
        static_cast<double>(ms.total_picks) + 2.0;
    const double smoothed_rate =
        denom > 0.0 ? (static_cast<double>(ms.winner_picks) + 1.0) / denom : 0.0;
    const double scaled =
        std::llround(smoothed_rate * static_cast<double>(kWinRateScale));
    if (scaled <= 0) {
        return 1U;
    }
    if (scaled > static_cast<double>(std::numeric_limits<uint32_t>::max())) {
        return std::numeric_limits<uint32_t>::max();
    }
    return static_cast<uint32_t>(scaled);
}

uint32_t clampToUint32(uint64_t val) {
    if (val == 0ULL) {
        return 1U;
    }
    if (val > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max())) {
        return std::numeric_limits<uint32_t>::max();
    }
    return static_cast<uint32_t>(val);
}

std::vector<BookEntry> buildPositionBook(uint64_t hash,
                                         const MoveStatsMap& move_map) {
    struct CandidateItem {
        uint32_t move_val;
        MoveStats ms;
    };

    std::vector<CandidateItem> candidates;
    candidates.reserve(move_map.size());

    for (const auto& [move_val, ms] : move_map) {
        if (ms.winner_picks > 0) {
            candidates.push_back({move_val, ms});
        }
    }

    if (candidates.empty()) {
        return {};
    }

    bool use_win_rate = (candidates.size() >= kWinRateCandidateThreshold);
    std::size_t unique_max_index = candidates.size();

    if (!use_win_rate) {
        // 候補手が4手未満の場合：最も多く指された手（total_picks）が1つに決まるか確認
        uint64_t max_total = 0;
        for (const auto& c : candidates) {
            if (c.ms.total_picks > max_total) {
                max_total = c.ms.total_picks;
            }
        }

        std::size_t max_count = 0;
        for (std::size_t i = 0; i < candidates.size(); ++i) {
            if (candidates[i].ms.total_picks == max_total) {
                ++max_count;
                unique_max_index = i;
            }
        }

        // 最多手が複数あってばらけている場合は勝率ベースへ切り替え
        if (max_count != 1) {
            use_win_rate = true;
        }
    }

    std::vector<BookEntry> pos_entries;
    if (!use_win_rate && unique_max_index < candidates.size()) {
        // 最多手が1つに決まった場合：その手だけを採用
        const auto& best = candidates[unique_max_index];
        pos_entries.push_back(
            {hash, Move32::fromValue(best.move_val), clampToUint32(best.ms.total_picks)});
    } else {
        // 候補手が4手以上、または最多手がばらけた場合：勝率重みで全候補手を出力
        pos_entries.reserve(candidates.size());
        for (const auto& c : candidates) {
            const uint32_t weight = calcWinRateWeight(c.ms);
            if (weight > 0U) {
                pos_entries.push_back(
                    {hash, Move32::fromValue(c.move_val), weight});
            }
        }
    }

    std::sort(pos_entries.begin(), pos_entries.end(),
              [](const BookEntry& a, const BookEntry& b) {
                  if (a.count != b.count) {
                      return a.count > b.count;
                  }
                  return a.move.value() < b.move.value();
              });

    return pos_entries;
}

void writeBookEntries(std::ofstream& output,
                      const std::vector<BookEntry>& entries,
                      const fs::path& path) {
    if (!entries.empty() &&
        !output.write(reinterpret_cast<const char*>(entries.data()),
                       static_cast<std::streamsize>(entries.size() *
                                                    sizeof(BookEntry)))) {
        throw std::runtime_error("failed to write book file: " + path.string());
    }
    if (!output) {
        throw std::runtime_error("failed to write book file: " + path.string());
    }
}

void printProgress(const char* phase, std::size_t done, std::size_t total,
                   int& last_percent, const char* count_label,
                   std::size_t count) {
    if (total == 0) {
        return;
    }
    const int percent = static_cast<int>((done * 100ULL) / total);
    if (percent != last_percent || done == total) {
        last_percent = percent;
        std::cout << "\r" << phase << " " << percent << "% (" << done << "/"
                  << total << ") | " << count_label << ": " << count
                  << std::flush;
        if (done == total) {
            std::cout << '\n';
        }
    }
}

void generate(const fs::path& input_dir, const fs::path& output_book) {
    if (!fs::is_directory(input_dir)) {
        throw std::runtime_error("input directory does not exist: " +
                                 input_dir.string());
    }

    const auto initial_position =
        nshogi::core::PositionBuilder::getInitialPosition();
    const std::string hirate_csa =
        nshogi::io::csa::positionToCSA(initial_position);

    std::vector<MoveObservation> observations;
    std::vector<fs::path> csa_files;
    for (const auto& entry : fs::recursive_directory_iterator(input_dir)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        std::string extension = entry.path().extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char ch) {
                           return static_cast<char>(std::tolower(ch));
                       });
        if (extension == ".csa") {
            csa_files.push_back(entry.path());
        }
    }

    std::size_t decisive_games = 0;
    int last_percent = -1;
    const std::size_t total_files = csa_files.size();

    for (std::size_t i = 0; i < total_files; ++i) {
        const auto& path = csa_files[i];
        try {
            const std::string csa = readFile(path);
            const GameResult result = parseGameResult(csa);
            if (result != GameResult::None) {
                const auto game = nshogi::io::csa::StateBuilder::newState(csa);
                if (nshogi::io::csa::positionToCSA(game.getInitialPosition()) ==
                    hirate_csa) {
                    addGame(game, result, observations);
                    ++decisive_games;
                }
            }
        } catch (const std::exception& error) {
            std::cerr << "\nSkipping " << path << ": " << error.what() << '\n';
            last_percent = -1;
        }

        printProgress("Processing CSA files...", i + 1, total_files,
                      last_percent, "Move observations", observations.size());
    }

    std::sort(observations.begin(), observations.end(),
              [](const MoveObservation& lhs, const MoveObservation& rhs) {
                  if (lhs.hash != rhs.hash) {
                      return lhs.hash < rhs.hash;
                  }
                  return lhs.move < rhs.move;
              });

    std::size_t total_positions = 0;
    for (std::size_t i = 0; i < observations.size();) {
        ++total_positions;
        const uint64_t hash = observations[i].hash;
        while (i < observations.size() && observations[i].hash == hash) {
            ++i;
        }
    }

    std::ofstream output(output_book, std::ios::binary | std::ios::trunc);
    if (!output) {
        throw std::runtime_error("cannot create book file: " +
                                 output_book.string());
    }

    std::size_t book_entries = 0;
    std::size_t position_index = 0;
    int build_percent = -1;
    for (std::size_t i = 0; i < observations.size();) {
        const uint64_t hash = observations[i].hash;
        MoveStatsMap move_map;

        while (i < observations.size() && observations[i].hash == hash) {
            const uint32_t move = observations[i].move;
            MoveStats& stats = move_map[move];
            while (i < observations.size() && observations[i].hash == hash &&
                   observations[i].move == move) {
                ++stats.total_picks;
                stats.winner_picks += observations[i].winner_picked;
                ++i;
            }
        }

        const auto entries = buildPositionBook(hash, move_map);
        writeBookEntries(output, entries, output_book);
        book_entries += entries.size();
        ++position_index;
        printProgress("Building book...", position_index, total_positions,
                      build_percent, "Book entries", book_entries);
    }
    output.close();
    if (!output) {
        throw std::runtime_error("failed to finish book file: " +
                                 output_book.string());
    }

    std::cout << "CSA files: " << total_files << '\n'
              << "Decisive hirate games: " << decisive_games << '\n'
              << "Move observations: " << observations.size() << '\n'
              << "Book entries: " << book_entries << '\n';
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc < 2 || argc > 3) {
        std::cerr << "Usage: " << argv[0] << " <csa_directory> [book.bin]\n";
        return 1;
    }

    const fs::path input_dir = argv[1];
    const fs::path output_book =
        argc >= 3 ? fs::path(argv[2]) : fs::path("book.bin");

    try {
        generate(input_dir, output_book);
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}