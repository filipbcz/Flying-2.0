#pragma once

#include "flying/core_sim/selected_package.hpp"
#include <atomic>
#include <map>
#include <set>
#include <memory>

namespace flying::locations
{
namespace fs = std::filesystem;
using Cell = std::pair<int, int>;
constexpr int columns = 80, rows = 125, intervals = 128;
struct Position
{
  double lon, lat;
  Cell cell() const;
};
struct Sample
{
  float height;
  unsigned char red, green, blue, alpha;
};
static_assert(sizeof(Sample) == 8);
struct File
{
  std::string hash;
  std::uintmax_t bytes;
};
struct Package
{
  std::map<std::string, File> files;
  std::set<Cell> cells;
  std::vector<core_sim::PilotScenarioLocation> starts;
};
struct Location
{
  std::string id, name, runways, package;
  Position point;
  std::vector<core_sim::PilotScenarioLocation> starts;
  std::string scene;
  bool detailed = false;
  double length = 0.;
};
struct Plan
{
  std::set<std::string> packages;
  std::set<Cell> cells;
  std::uintmax_t bytes = 0;
  bool gap = false;
  std::string prepare;
};
struct Transfer
{
  std::atomic_uint64_t completed = 0;
  std::atomic_bool cancel = false;
  std::atomic_bool preparing = false;
};
struct Catalog
{
  fs::path source, root, indexPath;
  std::string url;
  std::map<Cell, File> tiles;
  std::map<std::string, Package> packages;
  std::vector<Location> locations;
  std::set<Cell> installed;

  static Catalog load(const fs::path& index, const fs::path& destination);
  void scan();
  Plan plan(const Location& location, const Location* destination = nullptr,
            std::optional<Position> start = {}) const;
  void install(const Plan& plan, Transfer& transfer) const;
  std::vector<Sample> read_tile(Cell cell) const;
  // A sampler is local to one physics session. Keep the last cell off the I/O path at 240 Hz.
  struct HeightCache { Cell key{}; std::vector<Sample> samples; };
  std::optional<double> elevation(Position point, HeightCache* cache = nullptr) const;
  bool covered(Position point, Position end) const;
};
std::set<Cell> route(Position a, Position b);
void download(const std::string& url, const fs::path& output, const File& expected, Transfer& transfer);
} // namespace flying::locations
