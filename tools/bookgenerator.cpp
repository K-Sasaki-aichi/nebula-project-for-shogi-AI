#include "../src/nshogi/src/core/positionbuilder.h"
#include "../src/nshogi/src/core/state.h"
#include "../src/nshogi/src/core/types.h"
#include "../src/nshogi/src/io/csa.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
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

enum class Winner {
    None,
    Black,
    White,
};

using MoveCounts = std::unordered_map<uint32_t, uint64_t>;
using PositionCounts = std::unordered_map<uint64_t, MoveCounts>;

std::string readFileNormalized(const fs::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        throw std::runtime_error("cannot open file");
    }

    const std::streamoff size = input.tellg();
    if (size < 0) {
        throw std::runtime_error("failed to get file size");
    }

    std::string contents(static_cast<std::size_t>(size), '\0');
    input.seekg(0, std::ios::beg);
    if (size > 0 &&
        !input.read(contents.data(), static_cast<std::streamsize>(size))) {
        throw std::runtime_error("failed while reading file");
    }

    // インプレースで \r\n / \r を \n に正規化
    std::size_t write_pos = 0;
    for (std::size_t read_pos = 0; read_pos < contents.size(); ++read_pos) {
        const char c = contents[read_pos];
        if (c == '\r') {
            if (read_pos + 1 < contents.size() &&
                contents[read_pos + 1] == '\n') {
                ++read_pos;
            }
            contents[write_pos++] = '\n';
        } else {
            contents[write_pos++] = c;
        }
    }
    contents.resize(write_pos);
    return contents;
}

std::string_view trimView(std::string_view sv) noexcept {
    while (!sv.empty() &&
           (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() &&
           (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) {
        sv.remove_suffix(1);
    }
    return sv;
}

Winner parseWinner(std::string_view csa) {
    std::string_view black_name;
    std::string_view white_name;
    Winner summary_winner = Winner::None;
    char last_mover = '\0';
    char turn_to_move = '+';

    std::size_t line_start = 0;
    while (line_start < csa.size()) {
        const auto line_end = csa.find('\n', line_start);
        const std::string_view raw_line =
            (line_end == std::string_view::npos)
                ? csa.substr(line_start)
                : csa.substr(line_start, line_end - line_start);
        const std::string_view line = trimView(raw_line);

        if (!line.empty()) {
            if (line.size() > 2 && line[0] == 'N' && line[1] == '+') {
                black_name = trimView(line.substr(2));
            } else if (line.size() > 2 && line[0] == 'N' && line[1] == '-') {
                white_name = trimView(line.substr(2));
            } else if (line.rfind("'summary:", 0) == 0) {
                const auto win_pos = line.find("win:");
                if (win_pos != std::string_view::npos) {
                    std::string_view rest = trimView(line.substr(win_pos + 4));
                    const auto lose_pos = rest.rfind(" lose");
                    if (lose_pos != std::string_view::npos) {
                        rest = trimView(rest.substr(0, lose_pos));
                    }
                    if (!rest.empty()) {
                        if (rest == "black" ||
                            (!black_name.empty() && rest == black_name)) {
                            summary_winner = Winner::Black;
                        } else if (rest == "white" ||
                                   (!white_name.empty() && rest == white_name)) {
                            summary_winner = Winner::White;
                        }
                    }
                }
            } else if (line == "+" || line == "-") {
                turn_to_move = line[0];
            } else if ((line[0] == '+' || line[0] == '-') && line.size() >= 7 &&
                       std::isdigit(static_cast<unsigned char>(line[1]))) {
                last_mover = line[0];
                turn_to_move = (line[0] == '+') ? '-' : '+';
            } else if (line[0] == '%') {
                if (line.rfind("%TORYO", 0) == 0 ||
                    line.rfind("%TIME_UP", 0) == 0 ||
                    line.rfind("%ILLEGAL_MOVE", 0) == 0 ||
                    line.rfind("%OUTE_SENNICHITE", 0) == 0) {
                    const char loser =
                        (last_mover != '\0') ? (last_mover == '+' ? '-' : '+')
                                             : turn_to_move;
                    return (loser == '+') ? Winner::White : Winner::Black;
                }
                if (line.rfind("%KACHI", 0) == 0) {
                    const char winner_side =
                        (last_mover != '\0') ? (last_mover == '+' ? '-' : '+')
                                             : turn_to_move;
                    return (winner_side == '+') ? Winner::Black : Winner::White;
                }
                if (line.rfind("%SENNICHITE", 0) == 0 ||
                    line.rfind("%JISHOGI", 0) == 0 ||
                    line.rfind("%CHUDAN", 0) == 0 ||
                    line.rfind("%HIKIWAKE", 0) == 0) {
                    return Winner::None;
                }
            }
        }

        if (line_end == std::string_view::npos) {
            break;
        }
        line_start = line_end + 1;
    }

    return summary_winner;
}

constexpr Color plyToColor(uint16_t ply) noexcept {
    const uint32_t side_val =
        static_cast<uint32_t>(Color::Black) + static_cast<uint32_t>(ply % 2);
    return static_cast<Color>(side_val);
}

constexpr bool isWinnerPly(uint16_t ply, Winner winner) noexcept {
    const Color side = plyToColor(ply);
    if (winner == Winner::Black) {
        return side == Color::Black;
    }
    if (winner == Winner::White) {
        return side != Color::Black;
    }
    return false;
}

void addGame(const nshogi::core::State& game, Winner winner,
             PositionCounts& counts) {
    auto current = nshogi::core::StateBuilder::getInitialState();
    const uint16_t game_ply = game.getPly();

    for (uint16_t ply = 0; ply < game_ply; ++ply) {
        const Move32 move = game.getHistoryMove(ply);
        if (isWinnerPly(ply, winner)) {
            ++counts[current.getHash()][move.value()];
        }
        current.doMove(move);
    }
}

uint32_t toUint32Count(uint64_t count) {
    if (count > std::numeric_limits<uint32_t>::max()) {
        throw std::overflow_error("move count exceeds the book format");
    }
    return static_cast<uint32_t>(count);
}

std::vector<BookEntry> makeBook(const PositionCounts& counts,
                                std::size_t rank) {
    std::vector<BookEntry> entries;
    entries.reserve(counts.size());

    if (rank == 0) {
        for (const auto& [hash, move_counts] : counts) {
            if (move_counts.empty()) {
                continue;
            }
            const auto best_it = std::max_element(
                move_counts.begin(), move_counts.end(),
                [](const auto& lhs, const auto& rhs) {
                    if (lhs.second != rhs.second) {
                        return lhs.second < rhs.second;
                    }
                    return lhs.first > rhs.first;
                });
            entries.push_back({hash, Move32::fromValue(best_it->first),
                               toUint32Count(best_it->second)});
        }
    } else {
        std::vector<std::pair<uint32_t, uint64_t>> ranked_moves;
        for (const auto& [hash, move_counts] : counts) {
            if (rank >= move_counts.size()) {
                continue;
            }
            ranked_moves.assign(move_counts.begin(), move_counts.end());
            std::nth_element(ranked_moves.begin(),
                             ranked_moves.begin() +
                                 static_cast<std::ptrdiff_t>(rank),
                             ranked_moves.end(),
                             [](const auto& lhs, const auto& rhs) {
                                 if (lhs.second != rhs.second) {
                                     return lhs.second > rhs.second;
                                 }
                                 return lhs.first < rhs.first;
                             });

            const auto [move, count] = ranked_moves[rank];
            entries.push_back(
                {hash, Move32::fromValue(move), toUint32Count(count)});
        }
    }

    std::sort(entries.begin(), entries.end(),
              [](const BookEntry& lhs, const BookEntry& rhs) {
                  return lhs.hash < rhs.hash;
              });
    return entries;
}

void writeBook(const fs::path& path, const std::vector<BookEntry>& entries) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        throw std::runtime_error("cannot create book file: " + path.string());
    }

    if (!entries.empty()) {
        output.write(
            reinterpret_cast<const char*>(entries.data()),
            static_cast<std::streamsize>(entries.size() * sizeof(BookEntry)));
    }
    if (!output) {
        throw std::runtime_error("failed while writing book file: " +
                                 path.string());
    }
}

void showProgress(std::size_t completed, std::size_t total,
                  std::size_t positions, int& last_percent) {
    if (total == 0) {
        return;
    }
    constexpr std::size_t kBarWidth = 20;
    const int percent = static_cast<int>((completed * 100ULL) / total);
    if (percent != last_percent || completed == total) {
        last_percent = percent;
        const std::size_t filled =
            static_cast<std::size_t>(percent) * kBarWidth / 100U;

        std::cout << '\r' << "Progress [";
        for (std::size_t i = 0; i < kBarWidth; ++i) {
            std::cout << (i < filled ? '#' : ' ');
        }
        std::cout << "] " << percent << "% (" << completed << '/' << total << ')'
                  << " | positions: " << positions << std::flush;
        if (completed == total) {
            std::cout << '\n';
        }
    }
}

void generate(const fs::path& input_dir,
              const std::array<fs::path, 3>& book_paths) {
    if (!fs::is_directory(input_dir)) {
        throw std::runtime_error("input directory does not exist: " +
                                 input_dir.string());
    }

    for (std::size_t i = 0; i < book_paths.size(); ++i) {
        for (std::size_t j = i + 1; j < book_paths.size(); ++j) {
            if (fs::absolute(book_paths[i]) == fs::absolute(book_paths[j])) {
                throw std::runtime_error("the output files must be different");
            }
        }
    }

    const auto initial_position =
        nshogi::core::PositionBuilder::getInitialPosition();
    const std::string hirate_csa =
        nshogi::io::csa::positionToCSA(initial_position);

    std::vector<fs::path> csa_files;
    csa_files.reserve(65536);
    for (const auto& entry : fs::recursive_directory_iterator(input_dir)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        std::string extension = entry.path().extension().string();
        for (char& ch : extension) {
            ch = static_cast<char>(
                std::tolower(static_cast<unsigned char>(ch)));
        }
        if (extension == ".csa") {
            csa_files.push_back(entry.path());
        }
    }

    PositionCounts counts;
    const std::size_t total_files = csa_files.size();
    counts.reserve(total_files * 32U);

    std::size_t won_games = 0;
    int last_percent = -1;

    for (std::size_t i = 0; i < total_files; ++i) {
        const auto& path = csa_files[i];
        try {
            const std::string csa = readFileNormalized(path);
            const Winner winner = parseWinner(csa);
            if (winner != Winner::None) {
                const auto game = nshogi::io::csa::StateBuilder::newState(csa);
                if (nshogi::io::csa::positionToCSA(game.getInitialPosition()) ==
                    hirate_csa) {
                    addGame(game, winner, counts);
                    ++won_games;
                }
            }
        } catch (const std::exception& error) {
            std::cerr << "\nSkipping " << path << ": " << error.what() << '\n';
            last_percent = -1;
        }

        showProgress(i + 1, total_files, counts.size(), last_percent);
    }

    const std::array<std::vector<BookEntry>, 3> books = {
        makeBook(counts, 0),
        makeBook(counts, 1),
        makeBook(counts, 2),
    };

    for (std::size_t rank = 0; rank < 3; ++rank) {
        writeBook(book_paths[rank], books[rank]);
    }

    std::cout << "CSA files: " << total_files << '\n'
              << "Won hirate games: " << won_games << '\n'
              << "1st-most-played book entries: " << books[0].size() << '\n'
              << "2nd-most-played book entries: " << books[1].size() << '\n'
              << "3rd-most-played book entries: " << books[2].size() << '\n';
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc < 2 || argc > 5) {
        std::cerr << "Usage: " << argv[0]
                  << " <csa_directory> [1st.bin] [2nd.bin] [3rd.bin]\n"
                  << "Defaults: book_1st.bin book_2nd.bin book_3rd.bin\n";
        return 1;
    }

    const fs::path input_dir = argv[1];
    const std::array<fs::path, 3> book_paths = {
        argc >= 3 ? fs::path(argv[2]) : fs::path("book_1st.bin"),
        argc >= 4 ? fs::path(argv[3]) : fs::path("book_2nd.bin"),
        argc >= 5 ? fs::path(argv[4]) : fs::path("book_3rd.bin"),
    };

    try {
        generate(input_dir, book_paths);
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}