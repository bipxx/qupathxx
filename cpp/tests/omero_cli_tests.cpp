#include "omero_cli.hpp"
#include "qupathxx/geometry.hpp"
#include "qupathxx/project.hpp"
#include "qupathxx/ome_zarr.hpp"
#include "qupathxx/interchange.hpp"
#include <nlohmann/json.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>

using namespace qpx;
using Json = nlohmann::json;
namespace fs = std::filesystem;
namespace {
const std::string server = "https://omero.example/";
const std::string store = "https://store.example/data/";
const std::string schema = "http://www.openmicroscopy.org/Schemas/OME/2016-06#";
void check(bool value, const char* why) {
    if (!value)
        throw std::runtime_error(why);
}
struct Transport : OmeroSessionTransport {
    std::map<std::string, OmeroHttpResponse> responses;
    std::vector<std::string> requests;
    std::vector<std::string> session_requests;
    bool private_fixture = false, open = false, logged_in = false;
    unsigned login_calls = 0, closed = 0;
    OmeroHttpResponse login_reply{200, "application/json", {}, {}};
    Json last_roi_write;
    unsigned roi_writes = 0;
    bool apply_roi_write = false, reject_roi_write = false;
    OmeroHttpResponse get(const std::string& url, std::size_t, std::uint32_t,
                          const std::atomic<bool>*) override {
        requests.push_back(url);
        if (private_fixture && url == server + "api/v0/m/images/7/")
            return {403, "application/json", {}, {}};
        return lookup(url);
    }
    void begin_session(const std::string& base) override {
        check(!open && base == server, "CLI opened an unexpected OMERO session");
        open = true;
    }
    void end_session() noexcept override {
        ++closed;
        open = logged_in = false;
    }
    OmeroHttpResponse session_get(const std::string& url, std::size_t, std::uint32_t,
                                  const std::atomic<bool>*) override {
        check(open && url.rfind(server, 0) == 0 && url.rfind(server + "external/", 0) != 0,
              "Private session was used outside the OMERO routes");
        check(logged_in || url == server + "api/" || url == server + "api/v0/token/",
              "OMERO queried a private route before login");
        session_requests.push_back(url);
        return lookup(url);
    }
    OmeroHttpResponse post_login(const std::string& form, std::size_t, std::uint32_t,
                                 const std::atomic<bool>*) override {
        check(open && !logged_in && session_requests.back() == server + "api/v0/token/",
              "OMERO login did not follow its token request");
        check(form == "server=2&username=viewer%20%26&password=pa%25ss%26%3D%20%2B&csrfmiddlewaretoken=token132",
              "OMERO login did not encode its form fields exactly");
        ++login_calls;
        logged_in = login_reply.status == 200;
        return login_reply;
    }
    OmeroHttpResponse post_roi_update(const std::string& body, const std::string& csrf, std::size_t,
                                      std::uint32_t, const std::atomic<bool>*) override {
        check(open && logged_in && csrf == "token132" && session_requests.back() == server + "api/v0/token/",
              "OMERO write did not use a fresh token in the authenticated session");
        ++roi_writes;
        last_roi_write = Json::parse(body);
        const auto image = last_roi_write.at("imageId").get<std::uint64_t>();
        const auto route = server + "api/v0/m/images/" + std::to_string(image) + "/rois/?offset=0&limit=200";
        auto current = Json::parse(lookup(route).body);
        Json ids = Json::object();
        for (auto update : last_roi_write.at("rois").at("modified")) {
            const auto old_id = update.at("oldId").get<std::string>();
            update.erase("oldId");
            Json* match = nullptr;
            for (auto& roi : current.at("data")) {
                const auto prefix = std::to_string(roi.at("@id").get<std::uint64_t>()) + ":";
                for (auto& value : roi.at("shapes"))
                    if (prefix + std::to_string(value.at("@id").get<std::uint64_t>()) == old_id)
                        match = &value;
            }
            check(match && !ids.contains(old_id) && match->at("@id") == update.at("@id") &&
                      match->at("@type") == update.at("@type"),
                  "CLI ROI update changed or repeated an oldId");
            if (apply_roi_write && !reject_roi_write)
                match->update(update);
            ids[old_id] = old_id;
        }
        if (apply_roi_write && !reject_roi_write)
            json(route, current);
        const auto ack = reject_roi_write ? R"({"ids":{},"errors":["fixture failure"]})"
                                          : Json{{"ids", ids}}.dump();
        return {200, "application/json", {}, {ack.begin(), ack.end()}};
    }
    OmeroHttpResponse lookup(const std::string& url) const {
        const auto found = responses.find(url);
        if (found == responses.end())
            throw std::runtime_error("Unexpected CLI request: " + url);
        return found->second;
    }
    void json(const std::string& url, const Json& value) {
        const auto text = value.dump();
        responses[url] = {200, "application/json", {}, {text.begin(), text.end()}};
    }
};
std::shared_ptr<Transport> fixture(unsigned dimension = 2) {
    auto transport = std::make_shared<Transport>();
    transport->json(
        server + "api/",
        {{"data", Json::array({{{"version", "0"}, {"url:base", server + "api/v0/"}}})}});
    const Json image = {{"@id", 7},
                        {"@type", schema + "Image"},
                        {"Name", "CLI fixture"},
                        {"Pixels",
                         {{"@id", 19},
                          {"SizeX", dimension},
                          {"SizeY", dimension},
                          {"SizeC", 1},
                          {"SizeZ", 1},
                          {"SizeT", 1},
                          {"Type", {{"value", "uint16"}}}}},
                        {"omero:details",
                         {{"externalInfo",
                           {{"EntityType", "com.glencoesoftware.ngff:multiscales"},
                            {"Lsid", "s3://store.example/data?anonymous=true"}}}}}};
    transport->json(server + "api/v0/m/images/7/", {{"data", image}});
    auto page = [](const std::string& kind) {
        return Json{
            {"meta", {{"offset", 2}, {"limit", 3}, {"totalCount", 3}}},
            {"data", Json::array({{{"@id", 9}, {"@type", schema + kind}, {"Name", "Result"}}})}};
    };
    transport->json(server + "api/v0/m/projects/?offset=2&limit=3", page("Project"));
    transport->json(server + "api/v0/m/projects/7/datasets/?offset=2&limit=3", page("Dataset"));
    transport->json(server + "api/v0/m/datasets/7/images/?offset=2&limit=3", page("Image"));
    transport->responses[server + "webclient/render_thumbnail/7/"] = {
        200, "image/jpeg", {}, {0xff, 0xd8, 0xff, 0xd9}};
    transport->json(
        server + "api/v0/m/images/7/rois/?offset=0&limit=200",
        {{"meta", {{"offset", 0}, {"limit", 200}, {"totalCount", 1}}},
         {"data", Json::array({{{"@id", 22},
                                {"@type", schema + "ROI"},
                                {"shapes", Json::array({{{"@id", std::uint64_t(INT64_MAX)},
                                                         {"@type", schema + "Point"},
                                                         {"X", .5},
                                                         {"Y", 1.5},
                                                         {"TheZ", 0},
                                                         {"TheT", 0}}})}}})}});
    transport->json(store + ".zgroup", {{"zarr_format", 2}});
    transport->json(
        store + ".zattrs",
        Json::parse(
            R"({"multiscales":[{"version":"0.4","axes":[{"name":"y","type":"space","unit":"micrometer"},{"name":"x","type":"space","unit":"micrometer"}],"datasets":[{"path":"0","coordinateTransformations":[{"type":"scale","scale":[0.5,0.5]}]}]}]})"));
    transport->json(store + "0/.zarray", {{"zarr_format", 2},
                                          {"shape", {dimension, dimension}},
                                          {"chunks", {dimension, dimension}},
                                          {"dtype", ">u2"},
                                          {"order", "C"},
                                          {"fill_value", 0},
                                          {"filters", nullptr},
                                          {"compressor", nullptr}});
    transport->responses[store + "0/0.0"] = {
        200, "application/octet-stream", {}, {0, 0, 0, 1, 0, 100, 255, 255}};
    if (dimension != 2) {
        auto& payload = transport->responses.at(store + "0/0.0").body;
        payload.resize(std::size_t(dimension) * dimension * 2);
        for (std::size_t i = 0; i < payload.size(); ++i)
            payload[i] = static_cast<std::uint8_t>(i ^ (i >> 8));
    }
    return transport;
}
struct Streams {
    std::ostringstream output, error;
    std::streambuf* old_output = std::cout.rdbuf(output.rdbuf());
    std::streambuf* old_error = std::cerr.rdbuf(error.rdbuf());
    ~Streams() {
        std::cout.rdbuf(old_output);
        std::cerr.rdbuf(old_error);
    }
};
struct Result {
    int status;
    std::string output, error;
};
Result invoke(std::vector<std::string> args, const std::shared_ptr<Transport>& transport,
              bool cancelled = false, std::istream* login_input = nullptr) {
    Streams streams;
    std::atomic<bool> cancellation{cancelled};
    const auto status = detail::omero_cli(args, cancellation, transport, login_input);
    return {status, streams.output.str(), streams.error.str()};
}
Result run(const std::string& command, std::vector<std::string> flags,
           const std::shared_ptr<Transport>& transport) {
    std::vector<std::string> args{command, "--server", server};
    args.insert(args.end(), flags.begin(), flags.end());
    return invoke(std::move(args), transport);
}
Json report(const Result& result) {
    check(result.status == 0 && result.error.empty(), result.error.c_str());
    auto json = Json::parse(result.output);
    check(json.at("schema") == "qpx.omero-cli/1" && json.at("server") == server,
          "CLI report contract changed");
    return json;
}

void ca_bundle_options(const fs::path& root) {
    const auto invalid = root / "invalid-ca.pem";
    std::ofstream(invalid, std::ios::binary) << "this is not a PEM certificate\n";
    for (const auto& path : {(root / "missing-ca.pem").u8string(), invalid.u8string(), std::string{}}) {
        auto transport = fixture();
        std::istringstream credentials("viewer &\npa%ss&= +\n");
        const auto failure = invoke({"image", "--server", server, "--id", "7", "--login-stdin", "2",
                                     "--ca-bundle", path}, transport, false, &credentials);
        check((failure.status == 1 || failure.status == 2) && failure.output.empty() &&
                  (failure.error.find("CA bundle") != std::string::npos ||
                   failure.error.find("--ca-bundle") != std::string::npos) &&
                  transport->requests.empty() && transport->session_requests.empty() && !transport->open &&
                  transport->login_calls == 0 && transport->closed == 0,
              "Invalid CA bundle was not refused before any CLI network I/O");
    }
#ifdef _WIN32
    // Authored public-only X.509 fixture. No private key is retained.
    const auto valid = root / "valid-ca.pem";
    std::ofstream(valid, std::ios::binary) << R"pem(-----BEGIN CERTIFICATE-----
MIIBWzCCAQKgAwIBAgIJAMJrOt2rYnPyMAoGCCqGSM49BAMCMCgxJjAkBgNVBAMT
HVF1UGF0aFhYIE9NRVJPIENMSSBGaXh0dXJlIENBMCAXDTI0MDEwMTAwMDAwMFoY
DzIwOTkwMTAxMDAwMDAwWjAoMSYwJAYDVQQDEx1RdVBhdGhYWCBPTUVSTyBDTEkg
Rml4dHVyZSBDQTBZMBMGByqGSM49AgEGCCqGSM49AwEHA0IABEs8ywzzEuO8N56C
TXRvXj5yrWKpz+YzQRBFATnBlX566J7Rsj8ia2DgSaQEzDsKGGThJ9AKxv/ftLe4
faCsikejEzARMA8GA1UdEwEB/wQFMAMBAf8wCgYIKoZIzj0EAwIDRwAwRAIgTOHM
rQyNRBAUflY5MvJDmxJ12dq/sNlrB2nFhR7y/isCIAzpoxmjU3gZAz/KlOxFm2PI
2empbUAgvfWUFS0oce8M
-----END CERTIFICATE-----
)pem";
    auto transport = fixture();
    const auto read = report(run("image", {"--id", "7", "--ca-bundle", valid.u8string()}, transport));
    check(read.at("image").at("pixels") == 19 && transport->requests.size() == 2,
          "CLI option parsing did not admit a valid PEM CA bundle");
#endif
}

void vector_roi_write(const fs::path& root) {
    auto transport = fixture(32);
    transport->private_fixture = true;
    transport->apply_roi_write = true;
    transport->json(server + "api/v0/token/", {{"data", "token132"}});
    const std::string success = R"({"success":true})";
    transport->login_reply.body.assign(success.begin(), success.end());
    const auto route = server + "api/v0/m/images/7/rois/?offset=0&limit=200";
    auto page = Json::parse(transport->lookup(route).body);
    const auto untouched = page.at("data").at(0).at("shapes").at(0).dump();
    const auto rectangle = Json{{"@id", 31}, {"@type", schema + "Rectangle"},
                                {"X", 1}, {"Y", 2}, {"Width", 5}, {"Height", 4}, {"TheC", 0}};
    const auto ellipse = Json{{"@id", 32}, {"@type", schema + "Ellipse"},
                              {"X", 8}, {"Y", 8}, {"RadiusX", 3}, {"RadiusY", 2}};
    const auto line = Json{{"@id", 33}, {"@type", schema + "Line"},
                           {"X1", 1}, {"Y1", 2}, {"X2", 3}, {"Y2", 5}};
    const auto polygon = Json{{"@id", 34}, {"@type", schema + "Polygon"}, {"Points", "1,1 6,1 4,5"}};
    page["data"][0]["shapes"].push_back(rectangle);
    page["data"][0]["shapes"].push_back(ellipse);
    page["data"].push_back({{"@id", 23}, {"@type", schema + "ROI"},
                             {"shapes", Json::array({line, polygon})}});
    page["meta"]["totalCount"] = 2;
    transport->json(route, page);
    const auto auth = [&](const std::string& command, const std::string& flag, const fs::path& file) {
        std::istringstream credentials("viewer &\npa%ss&= +\n");
        return report(invoke({command, "--server", server, "--id", "7", "--login-stdin", "2",
                              flag, file.u8string()}, transport, false, &credentials));
    };
    const auto original = root / "vector-source.geojson", edited = root / "vector-edited.geojson";
    const auto source = auth("rois", "--output", original);
    check(source.at("shapes") == 5, "CLI lost source shapes before vector write");
    auto geojson = Json::parse(std::ifstream(original, std::ios::binary));
    const auto feature = [&](const char* id) -> Json& {
        for (auto& value : geojson.at("features"))
            if (value.at("properties").at("metadata").at("qpx.omero.shape") == id)
                return value.at("geometry");
        throw std::runtime_error("CLI vector edit lost a source feature");
    };
    const auto set_analytic = [](Json& geometry, const Roi& roi) {
        const auto paths = roi.paths();
        Json ring = Json::array();
        for (const auto& point : paths.front())
            ring.push_back({point.x, point.y});
        ring.push_back(Json(ring.front()));
        const auto b = roi.bounds();
        geometry["coordinates"] = Json::array({ring});
        geometry["qupathxx"]["bounds"] = {b.x, b.y, b.width, b.height};
    };
    set_analytic(feature("31"), Roi::rectangle({2, 4, 5, 3}));
    set_analytic(feature("32"), Roi::ellipse({3, 6, 8, 4}));
    feature("33")["coordinates"] = {{1.25, 2}, {7, 5.5}};
    feature("34")["coordinates"] = {{{1, 1}, {7, 1}, {5, 5}, {1, 1}}};
    std::ofstream(edited, std::ios::binary) << geojson.dump();

    const auto written = auth("roi-write", "--input", edited);
    const Json ids = {{"22:31", "22:31"}, {"22:32", "22:32"},
                      {"23:33", "23:33"}, {"23:34", "23:34"}};
    const Json types = {{"22:31", "Rectangle"}, {"22:32", "Ellipse"},
                        {"23:33", "Line"}, {"23:34", "Polygon"}};
    check(written.at("state") == "server-verified" && written.at("updated") == 4 &&
              written.at("ids") == ids && written.at("updated_types") == types &&
              written.at("before_rois_sha256") == source.at("rois_sha256") &&
              written.at("after_rois_sha256") != source.at("rois_sha256") &&
              transport->roi_writes == 1 && transport->requests.empty(),
          "CLI vector batch did not verify the exact types, identities and digests in one POST");
    const auto& posted = transport->last_roi_write.at("rois").at("modified");
    check(posted.size() == 4 && posted.at(0).at("TheC") == 0 && posted.at(0).at("X") == 2.0 &&
              posted.at(0).at("Height") == 3.0 && posted.at(1).at("X") == 7.0 &&
              posted.at(1).at("RadiusX") == 4.0 && posted.at(2).at("X1") == 1.25 &&
              posted.at(2).at("Y2") == 5.5 && posted.at(3).at("Points") == "1,1 7,1 5,5",
          "CLI vector batch changed original planes or exact geometry");
    const auto after = Json::parse(transport->lookup(route).body);
    check(after.at("data").at(0).at("shapes").at(0).dump() == untouched,
          "CLI vector write changed an untouched original shape");
}

void private_routes(const fs::path& root) {
    const auto credentials = "viewer &\r\npa%ss&= +\r\n";
    const auto authenticated_fixture = [] {
        auto transport = fixture();
        transport->private_fixture = true;
        transport->json(server + "api/v0/token/", {{"data", "token132"}});
        transport->json(server + "login-reply", {{"success", true}});
        transport->login_reply = transport->lookup(server + "login-reply");
        return transport;
    };
    auto transport = authenticated_fixture();
    check(run("image", {"--id", "7"}, transport).status == 1, "Private image allowed anonymous access");
    const std::vector<std::string> auth{"image", "--server", server, "--id", "7", "--login-stdin", "2"};
    check(invoke(auth, transport).status == 1 && transport->session_requests.empty(),
          "Missing redirected credentials reached the transport");
    std::istringstream overlong(std::string(1025, 'a') + "\nignored\n");
    check(invoke(auth, transport, false, &overlong).status == 1 && transport->session_requests.empty(),
          "Overlong login input reached the transport");
    std::istringstream success(credentials);
    check(report(invoke(auth, transport, false, &success)).at("image").at("pixels") == 19,
          "Private OMERO image metadata was lost");
    check(transport->login_calls == 1 && transport->closed == 1 && !transport->open,
          "Private session was not released after a successful read");

    transport = authenticated_fixture();
    const std::string error_body = "{\"success\":false,\"error\":\"private-response-sentinel\"}";
    transport->login_reply.body.assign(error_body.begin(), error_body.end());
    std::istringstream denied(credentials);
    const auto failure = invoke(auth, transport, false, &denied);
    check(failure.status == 1 && failure.output.empty() && failure.error.find("login was refused") != std::string::npos &&
          failure.error.find("private-response-sentinel") == std::string::npos && transport->closed == 1 &&
          transport->session_requests.size() == 2, "Login failure leaked a response or queried data");

    transport = authenticated_fixture();
    transport->login_reply = {307, "text/html", "https://other.example/", {}};
    std::istringstream post_redirect(credentials);
    const auto post_refused = invoke(auth, transport, false, &post_redirect);
    check(post_refused.status == 1 && post_refused.error.find("HTTP 307") != std::string::npos &&
          transport->login_calls == 1 && transport->requests.empty() &&
          transport->session_requests.size() == 2 && transport->closed == 1,
          "OMERO followed a login redirect");

    transport = authenticated_fixture();
    transport->responses[server + "api/v0/m/images/7/"] = {302, "text/html", "https://other.example/", {}};
    std::istringstream redirect(credentials);
    const auto redirected = invoke(auth, transport, false, &redirect);
    check(redirected.status == 1 && redirected.error.find("leaves the selected HTTPS server") != std::string::npos &&
          transport->requests.empty() && transport->session_requests.size() == 3 && transport->closed == 1,
          "Authenticated OMERO redirect left the selected base");

    transport = authenticated_fixture();
    auto response = transport->responses.at(server + "api/v0/m/images/7/");
    auto image = Json::parse(response.body);
    image["data"]["omero:details"]["externalInfo"]["Lsid"] = "s3://omero.example/external?anonymous=true";
    transport->json(server + "api/v0/m/images/7/", image);
    for (const auto* key : {".zgroup", ".zattrs", "0/.zarray", "0/0.0"})
        transport->responses[server + "external/" + key] = transport->lookup(store + key);
    std::istringstream raw_login(credentials);
    const auto raw = invoke({"raw", "--server", server, "--id", "7", "--login-stdin", "2", "--x", "0",
                            "--y", "0", "--width", "2", "--height", "2", "--bundle",
                            (root / "private-raw.zip").u8string()}, transport, false, &raw_login);
    check(report(raw).at("representation") == "original-channel-samples" &&
          transport->requests.size() >= 4 && transport->closed == 1,
          "Private metadata with an anonymous same-origin store failed");
    for (const auto& url : transport->requests)
        check(url.rfind(server + "external/", 0) == 0, "OMERO used the anonymous route for private data");
    check(raw.output.find("token132") == std::string::npos && raw.output.find("pa%ss") == std::string::npos,
          "Private OMERO report exposed credentials");
}
void captured_private_routes(const fs::path& root, const fs::path& capture) {
    std::ifstream input(capture, std::ios::binary);
    check(bool(input), "Missing captured OMERO response fixture");
    const auto fixture = Json::parse(input);
    check(fixture.at("user") == 2 && fixture.at("group") == 4 &&
          fixture.at("anonymous_status") == 403 && fixture.at("bad_password_status") == 403,
          "Unexpected private fixture identity");
    auto transport = std::make_shared<Transport>();
    for (const auto& entry : fixture.at("responses").items()) {
        auto reply = entry.value();
        if (entry.key() == "api/")
            reply.at("data").at(0).at("url:base") = server + "api/v0/";
        transport->json(server + entry.key(), reply);
    }
    transport->json(server + "api/v0/token/", {{"data", "token132"}});
    const std::string success = R"({"success":true})";
    transport->login_reply.body.assign(success.begin(), success.end());
    const auto read = [&](const std::string& command, std::vector<std::string> args) {
        std::vector<std::string> options{command, "--server", server, "--login-stdin", "2"};
        options.insert(options.end(), args.begin(), args.end());
        std::istringstream credentials("viewer &\npa%ss&= +\n");
        return report(invoke(std::move(options), transport, false, &credentials));
    };
    for (const auto& [command, name] : {std::pair{"projects", "QPX Private Study"},
                                      std::pair{"datasets", "QPX Private Acquisition"},
                                      std::pair{"images", "QPX Private Image"}}) {
        std::vector<std::string> options{"--limit", "10"};
        if (std::string(command) != "projects") options.insert(options.end(), {"--id", "1"});
        const auto value = read(command, std::move(options));
        check(value.at("objects") == Json::array({{{"id", 1}, {"name", name}}}),
              "Captured OMERO hierarchy changed during native replay");
    }
    const auto info = read("image", {"--id", "1"}).at("image");
    check(info.at("pixels") == 1 && info.at("width") == 9 && info.at("height") == 7 &&
          info.at("channels") == 1 && info.at("z_planes") == 2 && info.at("timepoints") == 2 &&
          info.at("pixel_type") == "uint16", "Captured OMERO image metadata changed during native replay");
    const auto original = root / "captured-roi.geojson";
    check(read("rois", {"--id", "1", "--z", "1", "--t", "1", "--output", original.u8string()}).at("shapes") == 1,
          "Captured OMERO ROI was lost");
    auto geojson = Json::parse(std::ifstream(original, std::ios::binary));
    auto& geometry = geojson.at("features").at(0).at("geometry");
    const auto& original_shape = geojson.at("omero_source_shapes").at("1").at("source");
    check(geometry.at("coordinates") == Json::array({2.25, 3.5}) && original_shape.at("TheC") == 0 &&
          original_shape.at("TheZ") == 1 && original_shape.at("TheT") == 1,
          "Captured OMERO ROI geometry or plane changed during native replay");
    geometry["coordinates"] = Json::array({2.75, 4.0});
    const auto edited = root / "captured-roi-edit.geojson", updates = root / "captured-roi-updates.json";
    std::ofstream(edited, std::ios::binary) << geojson.dump();
    read("roi-exchange", {"--id", "1", "--z", "1", "--t", "1", "--input", edited.u8string(),
                          "--output", updates.u8string()});
    const auto exchange = Json::parse(std::ifstream(updates, std::ios::binary));
    const auto& roi = exchange.at("data").at(0);
    const auto& shape = roi.at("shapes").at(0);
    check(roi.at("@id") == 1 && shape.at("@id") == 1 && shape.at("X") == 2.75 && shape.at("Y") == 4.0 &&
          shape.at("TheZ") == 1 && shape.at("TheT") == 1 && shape.at("TheC") == 0,
          "Captured OMERO edits lost source identity or geometry");
    check(transport->requests.empty() && transport->login_calls == 6 && transport->closed == 6,
          "Captured OMERO replay escaped the authenticated session");
    const std::vector<std::string> plane{"--id", "1", "--z", "1", "--t", "1", "--input"};
    auto flags = plane;
    flags.push_back(original.u8string());
    const auto unchanged = read("roi-write", flags);
    check(unchanged.at("state") == "unchanged" && unchanged.at("updated_types") == Json::object() &&
              transport->roi_writes == 0,
          "Unchanged OMERO shapes were sent to the server");
    flags.back() = edited.u8string();
    check(run("roi-write", flags, transport).status == 2 && transport->roi_writes == 0,
          "Unauthenticated write reached the transport");
    const auto attempt = [&] {
        std::vector<std::string> args{"roi-write", "--server", server, "--login-stdin", "2"};
        args.insert(args.end(), flags.begin(), flags.end());
        std::istringstream credentials("viewer &\npa%ss&= +\n");
        return invoke(std::move(args), transport, false, &credentials);
    };
    transport->reject_roi_write = true;
    check(attempt().error.find("not verified") != std::string::npos && transport->roi_writes == 1,
          "Application errors in an HTTP 200 ROI response were accepted or retried");
    transport->reject_roi_write = false;
    check(attempt().error.find("not verified") != std::string::npos && transport->roi_writes == 2,
          "Acknowledgement without matching readback was accepted or retried");
    transport->apply_roi_write = true;
    const auto written = read("roi-write", flags);
    check(written.at("state") == "server-verified" && written.at("updated") == 1 &&
          written.at("ids") == Json{{"1:1", "1:1"}} &&
          written.at("updated_types") == Json{{"1:1", "Point"}} &&
          written.at("before_rois_sha256") != written.at("after_rois_sha256"),
          "ROI update did not report exact verified IDs and digests");
    auto expected_write = shape;
    expected_write.erase("omero:details");
    expected_write["oldId"] = "1:1";
    check(transport->last_roi_write == Json{{"imageId", 1}, {"rois", {{"modified", Json::array({expected_write})}}}},
          "ROI update payload differed from the validated edit");
    const auto stale = attempt();
    check(stale.status == 1 && stale.error.find("exact source") != std::string::npos && transport->roi_writes == 3,
          "Stale ROI edits were posted to the server");
}
void routes(const fs::path& root, const std::shared_ptr<Transport>& transport) {
    check(invoke({"--help"}, transport).status == 0 && transport->requests.empty(),
          "Help made a request");
    for (const auto& command : {"projects", "datasets", "images"}) {
        std::vector<std::string> flags{"--offset", "2", "--limit", "3"};
        if (command != std::string("projects"))
            flags.insert(flags.end(), {"--id", "7"});
        const auto value = report(run(command, flags, transport));
        check(value.at("objects")[0].at("id") == 9 && value.at("offset") == 2,
              "CLI lost list IDs/pagination");
    }
    check(report(run("image", {"--id", "7"}, transport)).at("image").at("pixels") == 19,
          "CLI lost Pixels ID");
    const auto preview = root / "preview.jpg";
    check(report(run("preview", {"--id", "7", "--output", preview.u8string()}, transport))
                  .at("representation") == "uncalibrated-server-thumbnail-rgb8",
          "CLI preview acquired original sample semantics");
    check(fs::file_size(preview) == 4, "CLI did not save owned preview bytes");
    const auto raw = root / "raw.npy", receipt = root / "raw.json";
    const auto value = report(run("raw",
                                  {"--id",
                                   "7",
                                   "--x",
                                   "1",
                                   "--y",
                                   "0",
                                   "--width",
                                   "1",
                                   "--height",
                                   "2",
                                   "--first-channel",
                                   "0",
                                   "--channels",
                                   "1",
                                   "--z",
                                   "0",
                                   "--t",
                                   "0",
                                   "--max-chunks",
                                   "1",
                                   "--transfer-bytes",
                                   "4096",
                                   "--output",
                                   raw.u8string(),
                                   "--receipt",
                                   receipt.u8string()},
                                  transport));
    check(value.at("receipt").at("selection").at("x") == 1 &&
              value.at("receipt").at("selection").at("height") == 2,
          "CLI changed native raw selection");
    std::ifstream file(raw, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(file)), {});
    check(bytes.size() >= 4 && bytes.substr(bytes.size() - 4) == std::string("\1\0\xff\xff", 4),
          "CLI raw export lost exact selected values/endian");
    const auto bundle = root / "raw.zip";
    const std::vector<std::string> bundle_flags{"--id", "7", "--x", "1", "--width", "1",
        "--height", "2", "--max-chunks", "1", "--transfer-bytes", "4096", "--bundle", bundle.u8string()};
    const auto bundled = report(run("raw", bundle_flags, transport));
    check(bundled.at("output_layout") == "raw-and-receipt-zip" &&
              bundled.at("receipt") == value.at("receipt") && fs::is_regular_file(bundle),
          "Bundle changed raw provenance or did not publish");
    auto offline = fixture();
    auto verified = invoke({"verify-raw-bundle", bundle.u8string()}, offline);
    check(verified.status == 0 && verified.error.empty() && offline->requests.empty(),
          "Bundle verification required transport");
    const auto verified_report = Json::parse(verified.output);
    check(verified_report.at("state") == "verified" &&
              verified_report.at("receipt") == bundled.at("receipt"),
          "Offline verification changed the bundle receipt");
    check(invoke({"verify-raw-bundle", bundle.u8string()}, offline, true).status == 130 &&
              offline->requests.empty(),
          "Cancelled bundle verification required transport");
    const auto extracted = root / "extracted.npy";
    const std::vector<std::string> extract_args{"extract-raw-bundle", bundle.u8string(), extracted.u8string()};
    check(invoke({"extract-raw-bundle", bundle.u8string()}, offline).status == 2,
          "Extraction with no destination did not refuse its arguments");
    check(invoke(extract_args, offline, true).status == 130 && !fs::exists(extracted),
          "Cancelled bundle extraction created output");
    const auto extracted_result = invoke(extract_args, offline);
    check(extracted_result.status == 0 && extracted_result.error.empty() && offline->requests.empty(),
          "Bundle extraction required transport or failed");
    const auto extracted_report = Json::parse(extracted_result.output);
    check(extracted_report.at("state") == "extracted" &&
              extracted_report.at("receipt") == verified_report.at("receipt"),
          "Extraction changed the verified receipt");
    std::ifstream extracted_stream(extracted, std::ios::binary);
    check(std::string((std::istreambuf_iterator<char>(extracted_stream)), {}) == bytes,
          "Extracted NPY differs from the standalone export");
    check(invoke(extract_args, offline).status == 1 && offline->requests.empty(),
          "Existing extraction destination did not refuse offline");

    const auto large_bundle = root / "multi-block.zip";
    report(run("raw", {"--id", "7", "--width", "257", "--height", "257", "--max-chunks", "1",
                       "--transfer-bytes", "1048576", "--bundle", large_bundle.u8string()}, fixture(257)));
    auto unused = fixture();
    check(run("raw", bundle_flags, unused).status != 0 && unused->requests.empty(),
          "Existing bundle did not refuse before network work");
    const auto rois = root / "rois.geojson", exchange = root / "exchange.json";
    check(report(run("rois", {"--id", "7", "--z", "0", "--t", "0", "--output", rois.u8string()},
                     transport))
                  .at("shapes") == 1,
          "CLI lost ROI plane selection");
    check(report(run("roi-exchange",
                     {"--id", "7", "--z", "0", "--t", "0", "--input", rois.u8string(), "--output",
                      exchange.u8string()},
                     transport))
                  .at("state") == "saved-offline-exchange",
          "CLI exchange claims remote mutation");
    std::ifstream exchanged(exchange);
    Json result;
    exchanged >> result;
    check(result.at("results")[0].at("shape") == std::uint64_t(INT64_MAX),
          "CLI exchange rounded original shape identity");
}
void refusals(const fs::path& root) {
    const std::vector<std::vector<std::string>> invalid = {
        {},
        {"unknown"},
        {"projects"},
        {"projects", "--server", server, "--id", "7"},
        {"image", "--server", server, "--id", "7", "--offset", "0"},
        {"image", "--server", server, "--id", "7", "--output", "unused"},
        {"image", "--server", server, "--id", "7", "--server", server},
        {"image", "--server", server, "--id"},
        {"image", "--server", server, "--id", "-1"},
        {"image", "--server", server, "--id", "7", "--timeout-ms", "99"},
        {"rois", "--server", server, "--id", "7", "--z", "4294967296", "--output", "unused"},
        {"raw", "--server", server, "--id", "7", "--width", "1", "--output", "unused", "--receipt",
         "unused-json"},
        {"raw", "--server", server, "--id", "7", "--width", "1", "--height", "1",
         "--bundle", "mixed.zip", "--receipt", "mixed.json"}};
    for (const auto& args : invalid) {
        auto transport = fixture();
        const auto result = invoke(args, transport);
        check(result.status == 2 && transport->requests.empty(),
              "Invalid CLI arguments performed I/O or changed exit status");
    }
    auto before_io = [&](const std::string& command, std::vector<std::string> flags) {
        auto transport = fixture();
        const auto result = run(command, std::move(flags), transport);
        check(result.status == 1 && !result.error.empty() && transport->requests.empty(),
              "CLI preflight made a remote request");
    };
    before_io("preview", {"--id", "7", "--output", (root / "preview.jpg").u8string()});
    before_io("raw", {"--id", "7", "--width", "1", "--height", "1", "--output",
                      (root / "same").u8string(), "--receipt", (root / "same").u8string()});
    before_io("raw", {"--id", "7", "--width", "1", "--height", "1", "--bundle",
                      (root / "missing-parent" / "raw.zip").u8string()});
#ifdef _WIN32
    before_io("raw",
              {"--id", "7", "--width", "1", "--height", "1", "--output",
               (root / "CaseAlias").u8string(), "--receipt", (root / "casealias").u8string()});
#endif
    before_io("roi-exchange", {"--id", "7", "--input", (root / "missing.geojson").u8string(),
                               "--output", (root / "missing-output").u8string()});
    auto transport = fixture();
    check(invoke({"image", "--server", server, "--id", "7"}, transport, true).status == 130 &&
              transport->requests.empty(),
          "Cancelled CLI request performed I/O");
    transport = fixture();
    transport->responses[server + "api/"].status = 403;
    check(run("image", {"--id", "7"}, transport).status == 1,
          "HTTP failure was reported as CLI success");
}
void preview_project(const fs::path& root, const std::string& manifest, const fs::path& jpeg) {
    auto transport = fixture();
    std::ifstream input(jpeg, std::ios::binary);
    check(bool(input), "Cannot open admitted preview fixture");
    transport->responses[server + "webclient/render_thumbnail/7/"].body = {
        std::istreambuf_iterator<char>(input), {}};
    const auto project = root / "preview.qpx";
    report(run("preview-project",
               {"--id", "7", "--reader-plugins", manifest, "--output", project.u8string()},
               transport));
    const auto saved = Project::open_without_journal_recovery(project.u8string());
    check(saved->images().size() == 1, "CLI preview project lost owned image");
    const auto doc = saved->document(saved->images()[0].id);
    check(!doc->server()->raw_metadata() && !doc->pixel_width_um() && !doc->pixel_height_um(),
          "CLI preview project gained original raw/calibration");
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (!has_ome_zarr() || !has_interchange()) {
            std::cout << "Extended OMERO CLI checks require native Zarr and GeoJSON support\n";
            return 77;
        }
        const bool captured = argc == 3 && std::string(argv[1]) == "--private-response-capture";
        check(argc == 1 || captured || argc == 5,
              "Expected optional --private-response-capture JSON or --reader-plugins MANIFEST --preview-jpeg JPEG");
        const auto root =
            fs::current_path() /
            ("omero-cli-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        check(fs::create_directory(root), "Unique CLI fixture directory");
        auto transport = fixture();
        routes(root, transport);
        refusals(root);
        ca_bundle_options(root);
        private_routes(root);
        if (has_geos()) vector_roi_write(root);
        if (captured) captured_private_routes(root, fs::u8path(argv[2]));
        if (argc == 5) {
            check(std::string(argv[1]) == "--reader-plugins" &&
                      std::string(argv[3]) == "--preview-jpeg",
                  "Invalid optional CLI test arguments");
            preview_project(root, argv[2], fs::u8path(argv[4]));
        }
        std::cout << "Native OMERO CLI: " << (argc == 5 ? 9 : 8)
                  << " command routes, exact raw/ROI facts, cancellation, invalid arguments and "
                     "preflight before I/O pass\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
