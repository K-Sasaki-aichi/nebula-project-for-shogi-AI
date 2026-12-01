#include "../src/nshogi/src/core/positionbuilder.h"
#include "../src/nshogi/src/core/state.h"
#include "../src/nshogi/src/core/types.h"
#include "../src/nshogi/src/io/csa.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using Move32 = nshogi::core::Move32;

namespace {

using MoveCounts = std::unordered_map<uint32_t, uint64_t>;
using PositionCounts = std::unordered_map<uint64_t, MoveCounts>;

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

bool isWonGame(const std::string& csa) {
    std::size_t line_start = 0;
    while (line_start < csa.size()) {
        const auto line_end = csa.find('\n', line_start);
        std::string line = csa.substr(
            line_start,
            line_end == std::string::npos ? std::string::npos
                                          : line_end - line_start);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        if (line.rfind("'summary:", 0) == 0) {
            const auto win_pos = line.find("win:");
            if (win_pos != std::string::npos) {
                const auto value_start = line.find_first_not_of(" \t", win_pos + 4);
                if (value_start == std::string::npos) {
                    return false;
                }
                const auto value_end = line.find_first_of(" \t", value_start);
                std::string winner = line.substr(
                    value_start,
                    value_end == std::string::npos ? std::string::npos
                                                   : value_end - value_start);
                std::transform(winner.begin(), winner.end(), winner.begin(),
                               [](unsigned char ch) {
                                   return static_cast<char>(std::tolower(ch));
                               });
                return !winner.empty() && winner != "draw" &&
                       winner != "jishogi" && winner != "sennichite";
            }
        }

        if (line_end == std::string::npos) {
            break;
        }
        line_start = line_end + 1;
    }
    return false;
}

void addGame(const nshogi::core::State& game, PositionCounts& counts) {
    auto current = nshogi::core::StateBuilder::getInitialState();
    const uint16_t game_ply = game.getPly();

    for (uint16_t ply = 0; ply < game_ply; ++ply) {
        const Move32 move = game.getHistoryMove(ply);
        ++counts[current.getHash()][move.value()];
        current.doMove(move);
    }
}

struct BookEntry {
    uint64_t hash;
    Move32 move;
    uint32_t count;
};

std::vector<BookEntry> makeBook(const PositionCounts& counts,
                                std::size_t rank) {
    std::vector<BookEntry> entries;
    entries.reserve(counts.size());

    for (const auto& [hash, move_counts] : counts) {
        std::vector<std::pair<uint32_t, uint64_t>> ranked_moves(
            move_counts.begin(), move_counts.end());
        std::sort(ranked_moves.begin(), ranked_moves.end(),
                  [](const auto& lhs, const auto& rhs) {
                      if (lhs.second != rhs.second) {
                          return lhs.second > rhs.second;
                      }
                      return lhs.first < rhs.first;
                  });

        if (rank >= ranked_moves.size()) {
            continue;
        }
        const auto [move, count] = ranked_moves[rank];
        if (count > std::numeric_limits<uint32_t>::max()) {
            throw std::overflow_error("move count exceeds the book format");
        }
        entries.push_back(
            {hash, Move32::fromValue(move), static_cast<uint32_t>(count)});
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

    for (const auto& entry : entries) {
        output.write(reinterpret_cast<const char*>(&entry.hash),
                     sizeof(entry.hash));
        output.write(reinterpret_cast<const char*>(&entry.move),
                     sizeof(entry.move));
        output.write(reinterpret_cast<const char*>(&entry.count),
                     sizeof(entry.count));
    }
    if (!output) {
        throw std::runtime_error("failed while writing book file: " +
                                 path.string());
    }
}

void showProgress(std::size_t completed, std::size_t total) {
    constexpr std::size_t kBarWidth = 20;
    const std::size_t percent = completed * 100 / total;
    const std::size_t filled = percent * kBarWidth / 100;

    std::cout << '\r' << "Progress [";
    for (std::size_t i = 0; i < kBarWidth; ++i) {
        std::cout << (i < filled ? '#' : ' ');
    }
    std::cout << "] " << percent << "% (" << completed << '/' << total << ')'
              << std::flush;
    if (completed == total) {
        std::cout << '\n';
    }
}

void generate(const fs::path& input_dir, const fs::path& first_book,
              const fs::path& second_book) {
    if (!fs::is_directory(input_dir)) {
        throw std::runtime_error("input directory does not exist: " +
                                 input_dir.string());
    }
    if (fs::absolute(first_book) == fs::absolute(second_book)) {
        throw std::runtime_error("the two output files must be different");
    }

    const auto initial_position =
        nshogi::core::PositionBuilder::getInitialPosition();
    const std::string hirate_csa =
        nshogi::io::csa::positionToCSA(initial_position);
    PositionCounts counts;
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

    std::size_t won_games = 0;
    std::size_t next_progress_percent = 5;

    for (std::size_t i = 0; i < csa_files.size(); ++i) {
        const auto& path = csa_files[i];
        try {
            const std::string csa = readFile(path);
            if (isWonGame(csa)) {
                const auto game = nshogi::io::csa::StateBuilder::newState(csa);
                if (nshogi::io::csa::positionToCSA(game.getInitialPosition()) ==
                    hirate_csa) {
                    addGame(game, counts);
                    ++won_games;
                }
            }
        } catch (const std::exception& error) {
            std::cerr << "Skipping " << path << ": " << error.what() << '\n';
        }

        const std::size_t completed = i + 1;
        const std::size_t percent = completed * 100 / csa_files.size();
        if (percent >= next_progress_percent || completed == csa_files.size()) {
            showProgress(completed, csa_files.size());
            next_progress_percent = (percent / 5 + 1) * 5;
        }
    }

    const auto first_entries = makeBook(counts, 0);
    const auto second_entries = makeBook(counts, 1);
    writeBook(first_book, first_entries);
    writeBook(second_book, second_entries);

    std::cout << "CSA files: " << csa_files.size() << '\n'
              << "Won hirate games: " << won_games << '\n'
              << "Most-played book entries: " << first_entries.size() << '\n'
              << "Second-most-played book entries: " << second_entries.size()
              << '\n';
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc < 2 || argc > 4) {
        std::cerr << "Usage: " << argv[0]
                  << " <csa_directory> [most_played.bin] [second_most_played.bin]\n"
                  << "Defaults: book_most_played.bin book_second_most_played.bin\n";
        return 1;
    }

    const fs::path input_dir = argv[1];
    const fs::path first_book =
        argc >= 3 ? fs::path(argv[2]) : fs::path("book_most_played.bin");
    const fs::path second_book =
        argc >= 4 ? fs::path(argv[3]) : fs::path("book_second_most_played.bin");

    try {
        generate(input_dir, first_book, second_book);
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
