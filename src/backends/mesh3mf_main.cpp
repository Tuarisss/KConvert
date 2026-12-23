// Optional 3MF geometry helper. Linked only when the lib3mf SDK is available.
#include <Bindings/Cpp/lib3mf_implicit.hpp>
#include <zip.h>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <vector>

namespace {

constexpr zip_uint64_t maxEntry = 256ULL * 1024 * 1024;
constexpr zip_uint64_t maxExpanded = 512ULL * 1024 * 1024;
constexpr zip_int64_t maxEntries = 8192;

// lib3mf reads OPC package parts directly, without extracting them. Also bound
// expanded package size and reject suspicious path/entry types before parsing.
void checkArchive(const std::filesystem::path &path)
{
    int error = 0;
    using Archive = std::unique_ptr<zip_t, decltype(&zip_discard)>;
    Archive archive(zip_open(path.c_str(), ZIP_RDONLY | ZIP_CHECKCONS, &error), zip_discard);
    if (!archive)
        throw std::runtime_error("Invalid 3MF ZIP archive");
    const auto count = zip_get_num_entries(archive.get(), 0);
    if (count < 1 || count > maxEntries)
        throw std::runtime_error("Unsupported 3MF package entry count");
    zip_uint64_t expanded = 0;
    for (zip_uint64_t i = 0; i < static_cast<zip_uint64_t>(count); ++i) {
        zip_stat_t stat{};
        if (zip_stat_index(archive.get(), i, 0, &stat) != 0 ||
            !(stat.valid & ZIP_STAT_NAME) || !(stat.valid & ZIP_STAT_SIZE))
            throw std::runtime_error("Invalid 3MF package entry");
        const std::string_view name(stat.name);
        if (name.empty() || name.front() == '/' || name.find('\\') != std::string_view::npos ||
            name.find(':') != std::string_view::npos)
            throw std::runtime_error("Unsafe 3MF package part path");
        for (const auto &component : std::filesystem::path(name)) {
            if (component == "." || component == "..")
                throw std::runtime_error("Unsafe 3MF package part path");
        }
        if (stat.size > maxEntry || expanded > maxExpanded - stat.size)
            throw std::runtime_error("3MF package exceeds the expanded size limit");
        expanded += stat.size;
        zip_uint8_t opsys = 0;
        zip_uint32_t attributes = 0;
        if (zip_file_get_external_attributes(archive.get(), i, 0, &opsys, &attributes) == 0 &&
            opsys == ZIP_OPSYS_UNIX && ((attributes >> 16) & S_IFMT) == S_IFLNK)
            throw std::runtime_error("Symbolic links in a 3MF package are unsupported");
        if ((stat.valid & ZIP_STAT_ENCRYPTION_METHOD) && stat.encryption_method != ZIP_EM_NONE)
            throw std::runtime_error("Encrypted 3MF packages are unsupported");
    }
}

std::string extension(const std::filesystem::path &path)
{
    const auto value = path.extension().string();
    auto lower = value;
    for (char &character : lower) {
        if (character >= 'A' && character <= 'Z')
            character = static_cast<char>(character - 'A' + 'a');
    }
    return lower;
}

float millimetersPerUnit(Lib3MF::eModelUnit unit)
{
    using Unit = Lib3MF::eModelUnit;
    switch (unit) {
    case Unit::MicroMeter: return 0.001f;
    case Unit::MilliMeter: return 1.0f;
    case Unit::CentiMeter: return 10.0f;
    case Unit::Inch: return 25.4f;
    case Unit::Foot: return 304.8f;
    case Unit::Meter: return 1000.0f;
    }
    throw std::runtime_error("Unknown 3MF model unit");
}

template<typename Mesh>
bool hasBeamGeometry(const Mesh &mesh)
{
    if constexpr (requires { mesh->BeamLattice()->GetBeamCount(); }) {
        const auto beams = mesh->BeamLattice();
        if (beams && beams->GetBeamCount() > 0)
            return true;
        if constexpr (requires { beams->GetBallCount(); }) {
            if (beams && beams->GetBallCount() > 0)
                return true;
        }
    }
    return false;
}

void requireTriangleObjects(const Lib3MF::PModel &model)
{
    // Do not silently flatten away non-triangle geometry in a 3MF extension.
    const auto objects = model->GetObjects();
    while (objects->MoveNext()) {
        const auto object = objects->GetCurrentObject();
        if (!object->IsMeshObject() && !object->IsComponentsObject())
            throw std::runtime_error("3MF contains unsupported non-triangle geometry");
    }
    const auto meshes = model->GetMeshObjects();
    while (meshes->MoveNext()) {
        const auto mesh = meshes->GetCurrentMeshObject();
        if (hasBeamGeometry(mesh) || mesh->GetTriangleCount() == 0)
            throw std::runtime_error("3MF contains a beam lattice or non-polygon mesh");
    }
}

void requireGeometry(const Lib3MF::PModel &model)
{
    bool polygons = false;
    const auto iterator = model->GetMeshObjects();
    while (iterator->MoveNext()) {
        const auto mesh = iterator->GetCurrentMeshObject();
        polygons |= mesh->GetTriangleCount() > 0;
    }
    if (!polygons)
        throw std::runtime_error("No polygon geometry in the model");
}

void normalizeMillimeters(const Lib3MF::PModel &model)
{
    const float factor = millimetersPerUnit(model->GetUnit());
    const auto resources = model->GetMeshObjects();
    while (resources->MoveNext()) {
        const auto mesh = resources->GetCurrentMeshObject();
        // Bulk read avoids a library call for each coordinate. Typical STL
        // and 3MF inputs use millimeters, so validate all vertices but do not
        // rewrite any unchanged coordinates across the library ABI.
        std::vector<Lib3MF::sPosition> vertices;
        mesh->GetVertices(vertices);
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            auto &vertex = vertices[i];
            for (float &coordinate : vertex.m_Coordinates) {
                coordinate *= factor;
                if (!std::isfinite(coordinate))
                    throw std::runtime_error("A mesh coordinate is non-finite");
            }
            if (factor != 1.0f)
                mesh->SetVertex(static_cast<Lib3MF_uint32>(i), vertex);
        }
    }
    model->SetUnit(Lib3MF::eModelUnit::MilliMeter);
}

} // namespace

int main(int argc, char **argv)
{
    try {
        if (argc != 3)
            throw std::runtime_error("Usage: kconvert-mesh3mf <source.stl|3mf> <new-target.3mf|stl>");
        const std::filesystem::path source(argv[1]), target(argv[2]);
        if (!source.is_absolute() || !target.is_absolute() ||
            !std::filesystem::is_regular_file(source))
            throw std::runtime_error("Invalid mesh file paths");
        // symlink_status also detects a dangling destination symlink.
        if (std::filesystem::symlink_status(target).type() != std::filesystem::file_type::not_found)
            throw std::runtime_error("The destination already exists");
        const bool to3mf = extension(source) == ".stl" && extension(target) == ".3mf";
        const bool toStl = extension(source) == ".3mf" && extension(target) == ".stl";
        if (!to3mf && !toStl)
            throw std::runtime_error("This helper supports STL to 3MF and 3MF to STL only");
        if (toStl)
            checkArchive(source);

        auto wrapper = Lib3MF::CWrapper::loadLibrary();
        auto model = wrapper->CreateModel();
        auto reader = model->QueryReader(to3mf ? "stl" : "3mf");
        reader->SetStrictModeActive(true);
        reader->ReadFromFile(source.string());
        for (Lib3MF_uint32 i = 0; i < reader->GetWarningCount(); ++i) {
            Lib3MF_uint32 code = 0;
            std::cerr << "Reader warning: " << reader->GetWarning(i, code) << '\n';
        }
        if (toStl) {
            requireTriangleObjects(model);
            // Flatten the model's build items, including component transforms.
            auto flattened = model->MergeToModel();
            // The merged model is expected to retain source unit. Setting it
            // explicitly protects older lib3mf versions which reset it.
            flattened->SetUnit(model->GetUnit());
            model = std::move(flattened);
        } else {
            // STL has no unit metadata. Use millimeters by explicit convention.
            model->SetUnit(Lib3MF::eModelUnit::MilliMeter);
        }
        requireGeometry(model);
        normalizeMillimeters(model);
        auto writer = model->QueryWriter(to3mf ? "3mf" : "stl");
        writer->WriteToFile(target.string());
        if (!std::filesystem::is_regular_file(target) || std::filesystem::file_size(target) == 0)
            throw std::runtime_error("No mesh output was created");
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "Mesh conversion failed: " << error.what() << '\n';
        return 1;
    }
}
