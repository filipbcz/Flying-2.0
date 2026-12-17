#include "LocationCatalog.h"
#include <cstring>
#include "../../../../core_sim/src/package_io.hpp"

namespace flying::locations
{
namespace
{
using namespace core_sim::package_io;

void require_valid(bool valid, const char* message)
{
  if (!valid)
    throw std::runtime_error(message);
}

File parse_file(const JsonValue& value)
{
  const auto& object = as_object(value, "file");
  const auto hash = require_string(object, "sha256", "file");
  const auto bytes = require_number(object, "bytes", "file");
  require_valid(hash.size() == 64 && hash.find_first_not_of("0123456789abcdef") == std::string::npos &&
                    bytes > 0 && bytes <= 8. * 1024 * 1024 * 1024 && std::floor(bytes) == bytes,
                "Invalid file metadata");
  return {hash, static_cast<std::uintmax_t>(bytes)};
}

bool verified(const fs::path& path, const File& expected)
{
  return fs::is_regular_file(path) && fs::file_size(path) == expected.bytes && sha256_file(path) == expected.hash;
}

void fetch(const Catalog& catalog, const File& file, const fs::path& target, Transfer& transfer)
{
  if (transfer.cancel)
    throw std::runtime_error("Paused");
  if (verified(target, file))
  {
    transfer.completed += file.bytes;
    return;
  }
  fs::create_directories(target.parent_path());
  auto temporary = target;
  temporary += ".part";
  if (catalog.url.empty())
  {
    fs::copy_file(catalog.source / file.hash, temporary, fs::copy_options::overwrite_existing);
    transfer.completed += file.bytes;
  }
  else
  {
    download(catalog.url + "/" + file.hash, temporary, file, transfer);
  }
  if (!verified(temporary, file))
  {
    fs::remove(temporary);
    throw std::runtime_error("SHA-256 mismatch");
  }
  fs::rename(temporary, target);
}

Cell checked_cell(double x, double y)
{
  require_valid(x == std::floor(x) && y == std::floor(y) && x >= -180 * columns && x < 180 * columns &&
                    y >= -90 * rows && y < 90 * rows,
                "Invalid grid coordinates");
  return {static_cast<int>(x), static_cast<int>(y)};
}
} // namespace

Cell Position::cell() const
{
  return checked_cell(std::floor(lon * columns), std::floor(lat * rows));
}

Catalog Catalog::load(const fs::path& index, const fs::path& destination)
{
  Catalog result;
  result.root = destination;
  result.indexPath = index;
  result.source = index.parent_path() / "objects";
  const auto json = JsonParser(read_text_file(index)).parse();
  const auto& data = as_object(json, "catalog");
  const auto schema = require_string(data, "schema", "catalog");
  const bool detailed = schema == "flying.locations.v2";
  require_valid(detailed || schema == "flying.locations.v1", "Unsupported catalog");
  result.url = require_string(data, "baseUrl", "catalog");
  require_valid(result.url.empty() || result.url.starts_with("https://"), "Expected HTTPS source");
  if (result.url.ends_with('/'))
    result.url.pop_back();
  for (const auto& entry : require_array(data, "tiles", "catalog"))
  {
    const auto& object = as_object(entry, "tile");
    const auto key = checked_cell(require_number(object, "x", "tile"), require_number(object, "y", "tile"));
    const auto file = parse_file(entry);
    require_valid(file.bytes == sizeof(Sample) * (intervals + 1) * (intervals + 1) &&
                      result.tiles.emplace(key, file).second,
                  "Invalid or duplicate tile");
  }
  for (const auto& [hash, entry] : require_object(data, "packages", "catalog"))
  {
    auto& package = result.packages[hash];
    const auto& object = as_object(entry, "package");
    for (const auto& [name, member] : require_object(object, "files", "package"))
    {
      require_valid(!name.empty() && name.front() != '/' && name.find_first_of("\\:") == std::string::npos &&
                        name.find("..") == std::string::npos && name.find('\0') == std::string::npos,
                    "Invalid path");
      package.files.emplace(name, parse_file(member));
    }
    require_valid(package.files.at("install-manifest.json").hash == hash, "Invalid package identity");
    for (const auto& value : require_array(object, "cells", "package"))
    {
      const auto& cell = as_array(value, "cell");
      require_valid(cell.size() == 2 && cell[0].type == JsonValue::Type::number_value &&
                        cell[1].type == JsonValue::Type::number_value,
                    "Invalid cell");
      const auto key = checked_cell(cell[0].number, cell[1].number);
      require_valid(result.tiles.contains(key), "Missing terrain dependency");
      package.cells.insert(key);
    }
    require_valid(!package.cells.empty(), "Empty coverage");
  }
  std::set<std::string> ids;
  for (const auto& entry : require_array(data, "locations", "catalog"))
  {
    const auto& object = as_object(entry, "location");
    Location location{require_string(object, "id", "location"),
                      require_string(object, "name", "location"),
                      require_string(object, "runways", "location"),
                      require_string(object, "package", "location"),
                      {require_number(object, "lon", "location"), require_number(object, "lat", "location")},
                      {}};
    location.detailed = detailed;
    const auto cell = location.point.cell();
    require_valid(ids.insert(location.id).second, "Duplicate airport");
    if (detailed && location.package.empty())
    {
      require_valid(location.id.size() >= 3 && location.id.size() <= 8 &&
                        location.id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == std::string::npos,
                    "Invalid airport code");
    }
    else
    {
      const auto& pkg = result.packages.at(location.package);
      require_valid(pkg.cells.contains(cell), "Location missing terrain");
      if (detailed)
      {
        for (auto file : {"scene.json","sources.json","surface.bin","landscape.bin","night.bin","country.bin","airspace.bin"})
          require_valid(pkg.files.contains(std::string("flight/") + file), "Incomplete 3D flight scene");
        location.scene = pkg.files.at("flight/scene.json").hash;
      }
    }
    result.locations.push_back(std::move(location));
  }
  require_valid(!result.locations.empty(), "No locations");
  result.scan();
  return result;
}

void Catalog::scan()
{
  installed.clear();
  for (const auto& [cell, file] : tiles)
  {
    if (verified(root / "tiles" / file.hash, file))
      installed.insert(cell);
  }
  for (auto& [hash, package] : packages)
  {
    package.starts.clear();
    if (!fs::exists(root / hash / "install-manifest.json") ||
        !std::includes(installed.begin(), installed.end(), package.cells.begin(), package.cells.end()))
      continue;
    try
    {
      core_sim::SelectedPackageRuntime inspector;
      inspector.select(root, hash, hash);
      if (package.files.contains("flight/scene.json"))
      {
        const auto json = JsonParser(read_text_file(root / hash / "install-manifest.json")).parse();
        const auto& manifest = as_object(json,"manifest");
        const auto& files = require_object(manifest,"files","manifest");
        for (const auto& [name,file] : package.files)
          if (name != "install-manifest.json")
            require_valid(require_string(files,name,"manifest") == file.hash, "Flight file identity mismatch");
      }
      package.starts = inspector.current().locations;
    }
    catch (const std::exception&)
    {
      // A damaged package remains available for repair, never for starting a flight.
      continue;
    }
  }
  for (auto& location : locations)
  {
    location.starts.clear();
    if (location.package.empty()) continue;
    if (!location.scene.empty() && !packages.at(location.package).starts.empty())
    {
      try
      {
        const auto scene = JsonParser(read_text_file(root / location.package / "flight/scene.json")).parse();
        const auto& info = as_object(scene,"scene");
        require_valid(location.id == require_string(info,"id","scene"), "Wrong airport in scene");
        const auto& strip = as_object(require_array(info,"strips","scene").at(0),"runway");
        const auto& axis = require_array(strip,"axis","runway");
        const auto& a = as_array(axis.at(0),"threshold");
        const auto& b = as_array(axis.at(1),"threshold");
        location.length = std::hypot(b.at(0).number-a.at(0).number,b.at(1).number-a.at(1).number);
        require_valid(location.length > 80 && location.length < 5000 && location.runways.starts_with(
            require_string(strip,"designator","strip")), "Invalid flight runway");
      }
      catch (const std::exception&)
      {
        packages.at(location.package).starts.clear();
        continue;
      }
    }
    for (const auto& start : packages.at(location.package).starts)
    {
      if (start.aerodrome_id != location.id || !start.selectable)
        continue;
      const auto height = elevation({start.longitude_deg, start.latitude_deg});
      if (height && (start.ground_eligible || start.elevation_m + 450 > *height + 1.5))
        location.starts.push_back(start);
    }
  }
}

// Split at every grid crossing so a narrow gap cannot fall between distance samples.
std::set<Cell> route(Position a, Position b)
{
  std::set<Cell> cells{a.cell(), b.cell()};
  std::vector<double> cuts{0, 1};
  const auto crossings = [&cuts](double from, double to)
  {
    for (double i = std::floor(std::min(from, to)) + 1; i < std::max(from, to); ++i)
      cuts.push_back((i - from) / (to - from));
  };
  crossings(a.lon * columns, b.lon * columns);
  crossings(a.lat * rows, b.lat * rows);
  std::sort(cuts.begin(), cuts.end());
  for (std::size_t i = 1; i < cuts.size(); ++i)
  {
    if (cuts[i] - cuts[i - 1] < 1e-12)
      continue;
    const double t = (cuts[i] + cuts[i - 1]) / 2;
    cells.insert(Position{a.lon + (b.lon - a.lon) * t, a.lat + (b.lat - a.lat) * t}.cell());
  }
  return cells;
}

bool Catalog::covered(Position point, Position end) const
{
  for (Cell cell : route(point, end))
    if (!installed.contains(cell))
      return false;
  return true;
}

Plan Catalog::plan(const Location& location, const Location* destination, std::optional<Position> start) const
{
  Plan result;
  if (location.package.empty() || (destination && destination->package.empty()))
  {
    result.prepare = location.package.empty() ? location.id : destination->id;
    return result;
  }
  if (destination)
  {
    result.cells = route(start.value_or(location.point), destination->point);
    result.packages.insert(destination->package);
  }
  result.packages.insert(location.package);
  for (const auto& key : result.packages)
  {
    const auto& package = packages.at(key);
    result.cells.insert(package.cells.begin(), package.cells.end());
    if (package.starts.empty())
      for (const auto& [name, member] : package.files)
        result.bytes += member.bytes;
  }
  for (auto cell : result.cells)
  {
    if (!tiles.contains(cell))
      result.gap = true;
    else if (!installed.contains(cell))
      result.bytes += tiles.at(cell).bytes;
  }
  return result;
}

void Catalog::install(const Plan& request, Transfer& transfer) const
{
  require_valid(!request.gap && request.prepare.empty(), "Incomplete coverage");
  fs::create_directories(root);
  require_valid(fs::space(root).available >= request.bytes, "Not enough disk space");
  for (auto cell : request.cells)
  {
    if (installed.contains(cell))
      continue;
    const File& tile = tiles.at(cell);
    fetch(*this, tile, root / "tiles" / tile.hash, transfer);
  }
  for (const auto& hash : request.packages)
  {
    const auto& package = packages.at(hash);
    if (!package.starts.empty())
      continue;
    // Publish the manifest last. Even an interrupted repair must pass full validation to be selectable.
    for (const auto& [name, file] : package.files)
    {
      if (name != "install-manifest.json")
        fetch(*this, file, root / hash / name, transfer);
    }
    fetch(*this, package.files.at("install-manifest.json"), root / hash / "install-manifest.json", transfer);
    core_sim::SelectedPackageRuntime inspector;
    inspector.select(root, hash, hash);
  }
}

std::vector<Sample> Catalog::read_tile(Cell cell) const
{
  const auto& file = tiles.at(cell);
  const auto bytes = core_sim::package_io::read_text_file(root / "tiles" / file.hash);
  require_valid(bytes.size() == file.bytes && core_sim::package_io::sha256_text(bytes) == file.hash,
                "Damaged terrain");
  std::vector<Sample> data(bytes.size() / sizeof(Sample));
  std::memcpy(data.data(), bytes.data(), bytes.size());
  for (const auto& sample : data)
    require_valid(std::isfinite(sample.height), "Invalid terrain");
  return data;
}

std::optional<double> Catalog::elevation(Position point, HeightCache* cache) const
{
  const auto cell = point.cell();
  if (!installed.contains(cell))
    return {};
  HeightCache temporary;
  if (!cache) cache = &temporary;
  if (cache->key != cell || cache->samples.empty())
  {
    cache->samples = read_tile(cell);
    cache->key = cell;
  }
  const auto& data = cache->samples;
  const double x = (point.lon * columns - cell.first) * intervals;
  const double y = (point.lat * rows - cell.second) * intervals;
  const int i = static_cast<int>(x), j = static_cast<int>(y);
  const int a = j * (intervals + 1) + i, b = a + intervals + 1;
  const double u = x - i, v = y - j;
  if (u + v <= 1)
    return data[a].height * (1 - u - v) + data[a + 1].height * u + data[b].height * v;
  return data[b + 1].height * (u + v - 1) + data[b].height * (1 - u) + data[a + 1].height * (1 - v);
}
} // namespace flying::locations
