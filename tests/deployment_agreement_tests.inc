// GIGE-MEL-DEPLOY-003: version 3 image_agreements parser, offline binding and
// common-factory composition. Included by deployment_tests.cpp inside its
// anonymous namespace (uses its Calls/RecordingBackend and CHECK).

namespace deployment_v3 {
using E = b::ErrorCode;

std::string selected_row(std::string_view extra) {
    return row("camera-test-a", "synthetic", "mono_free_running_v1", "synthetic-0", extra);
}
std::string other_row(std::string_view extra) {
    return row("other", "synthetic", "mono_free_running_v1", "synthetic-0", extra);
}

struct Probe {
    const File& file;
    b::Result<s::DeploymentInstance> read(const std::string& text) const {
        file.replace(text);
        return s::read_deployment(file.path(), "camera-test-a");
    }
    void accept(const std::string& text, const std::vector<std::uint32_t>& ids) const {
        const auto result = read(text);
        if (!result)
            throw std::runtime_error("valid version 3 input rejected: " + result.error().message + ": " + text.substr(0, 200));
        const auto& parsed = result.value().session.image_agreements;
        CHECK(parsed.size() == ids.size());
        for (std::size_t i = 0; i < ids.size(); ++i)
            CHECK(parsed[i].product.value == ids[i] && parsed[i].expected == b::float32);
    }
    void reject(const std::string& text, E code = E::invalid_argument) const {
        const auto result = read(text);
        if (result || result.error().code != code)
            throw std::runtime_error("unexpected version 3 validation result for: " + text.substr(0, 200));
        // Log-safe: bounded trusted text, never instance, product or path bytes.
        const auto& message = result.error().message;
        CHECK(message.size() < 160 && message.find("camera-test-a") == std::string::npos &&
              message.find("31337") == std::string::npos && message.find("other") == std::string::npos &&
              message.find(file.path()) == std::string::npos);
    }
};

// Maximal list: 64 distinct, nonconsecutive IDs.
std::pair<std::string, std::vector<std::uint32_t>> maximal_list() {
    std::string list;
    std::vector<std::uint32_t> ids;
    for (std::uint32_t i = 0; i < s::deployment_max_image_agreements; ++i) {
        list += (i ? "," : "") + agreement(std::to_string(i * 1000));
        ids.push_back(i * 1000);
    }
    return {list, ids};
}

void valid_snapshots(const File& file) {
    const Probe p{file};
    // Version 3 inherits version 2: omission and an empty list keep integer-only.
    p.accept(document(selected_row(""), "3"), {});
    p.accept(document(selected_row(",\"image_agreements\":[]"), "3"), {});
    p.accept(document(selected_row(agreements({"100"})), "3"), {100});
    p.accept(document(selected_row(agreements({"100", "200"})), "3"), {100, 200});
    p.accept(document(selected_row(agreements({"7", "4294967295", "0", "31337"})), "3"), {7, UINT32_MAX, 0, 31337});
    // Agreements belong to their row: another row's list never leaks.
    p.accept(document(row() + ',' + row("module", "aravis", "cognex_cic_5000r_v1", "OFFLINE_ONLY",
        ",\"profile_module\":\"/opt/m.so\"" + agreements({"100"})), "3"), {});
    p.accept(document(other_row(agreements({"300"})) + ',' + selected_row(agreements({"100"})), "3"), {100});
    file.replace(document(row("module", "aravis", "cognex_cic_5000r_v1", "OFFLINE_ONLY",
        agreements({"200", "100"}) + ",\"profile_module\":\"/opt/m.so\",\"timestamp_domain\":\"device\""), "3"));
    const auto module = s::read_deployment(file.path(), "module");
    CHECK(module && module.value().profile_module == "/opt/m.so" &&
          module.value().session.settings.timestamp_domain == b::ClockDomain::device &&
          module.value().session.image_agreements.size() == 2 &&
          module.value().session.image_agreements[0].product.value == 200 &&
          module.value().session.image_agreements[1].product.value == 100);
    // Member order and exactly-decoded escaped names/tokens are irrelevant.
    p.accept(document(selected_row(",\"image_agreements\":[{\"representation\":\"ieee754_binary32_le\",\"product_id\":5}]"), "3"), {5});
    p.accept(document(selected_row(",\"image_\\u0061greements\":[{\"product\\u005fid\":6,"
                                   "\"representation\":\"ieee754_binary32_l\\u0065\"}]"), "3"), {6});
    p.accept("{\"instances\":[{\"image_agreements\":[" + agreement("9") + "],\"device_id\":\"synthetic-0\","
             "\"profile\":\"mono_free_running_v1\",\"backend\":\"synthetic\",\"instance\":\"camera-test-a\"}],"
             "\"version\":3,\"schema\":\"gige-mel.deployment\"}", {9});
    const auto [list, ids] = maximal_list();
    p.accept(document(selected_row(",\"image_agreements\":[" + list + "]"), "3"), ids);
    // Existing file-size limit still applies with the maximal list.
    const auto full = document(selected_row(",\"image_agreements\":[" + list + "]"), "3");
    file.replace(std::string(s::deployment_max_bytes - full.size(), ' ') + full);
    CHECK(s::read_deployment(file.path(), "camera-test-a").value().session.image_agreements.size() == 64);
    p.reject(std::string(s::deployment_max_bytes - full.size() + 1, ' ') + full);
}

// Each malformed list must fail in the selected row, in a preceding
// nonselected row, and in a nonselected row after a valid selected row.
std::vector<std::string> malformed_lists() {
    const auto one = [](std::string_view id, std::string_view token = "\"ieee754_binary32_le\"") {
        return "[" + agreement(id, token) + "]";
    };
    return {
        // Shapes and nesting.
        "null", "{}", "\"x\"", "1", "true", "[null]", "[1]", "[\"x\"]", "[[]]", "[{}]", "[[" + agreement("1") + "]]",
        // Product identifiers: sign, fraction, exponent, strings, booleans, null, overflow, nesting.
        one("-1"), one("-0"), one("-31337"), one("1.0"), one("100.5"), one("1e2"), one("1E2"), one("0e0"),
        one("\"100\""), one("true"), one("false"), one("null"), one("4294967296"),
        one("18446744073709551615"), one("18446744073709551616"), one("1" + std::string(400, '0')),
        one("[100]"), one("{\"value\":100}"),
        // Representation tokens: case, unsupported encodings, padding, NUL, type and nesting.
        one("1", "\"IEEE754_BINARY32_LE\""), one("1", "\"ieee754_binary32_LE\""), one("1", "\"Ieee754_binary32_le\""),
        one("1", "\"ieee754_binary32_be\""), one("1", "\"ieee754_binary64_le\""), one("1", "\"float32\""),
        one("1", "\"mono16\""), one("1", "\" ieee754_binary32_le\""), one("1", "\"ieee754_binary32_le\\u0000\""),
        one("1", "\"\""), one("1", "null"), one("1", "1"), one("1", "true"),
        one("1", "[\"ieee754_binary32_le\"]"), one("1", "{}"),
        // Members: missing, unknown, duplicate, escaped duplicates and wrong case.
        "[{\"product_id\":1}]", "[{\"representation\":\"ieee754_binary32_le\"}]",
        "[{\"product_id\":1,\"representation\":\"ieee754_binary32_le\",\"expected\":1}]",
        "[{\"product_id\":1,\"representation\":\"ieee754_binary32_le\",\"product_id\":1}]",
        "[{\"product_id\":1,\"product\\u005fid\":2,\"representation\":\"ieee754_binary32_le\"}]",
        "[{\"product_id\":1,\"representation\":\"ieee754_binary32_le\",\"repr\\u0065sentation\":\"ieee754_binary32_le\"}]",
        "[{\"Product_id\":1,\"representation\":\"ieee754_binary32_le\"}]",
        // Duplicate product IDs, including identical declarations.
        "[" + agreement("100") + "," + agreement("100") + "]", "[" + agreement("0") + "," + agreement("0") + "]",
        "[" + agreement("100") + "," + agreement("200") + "," + agreement("100") + "]",
        "[" + agreement("4294967295") + "," + agreement("4294967295") + "]",
    };
}

void invalid_snapshots(const File& file) {
    const Probe p{file};
    for (const auto& bad : malformed_lists()) {
        const auto member = ",\"image_agreements\":" + bad;
        p.reject(document(selected_row(member), "3"));
        p.reject(document(other_row(member) + ',' + selected_row(agreements({"100"})), "3"));
        p.reject(document(selected_row(agreements({"100"})) + ',' + other_row(member), "3"));
    }
    const auto [list, ids] = maximal_list();
    p.reject(document(selected_row(",\"image_agreements\":[" + list + "," + agreement("31337") + "]"), "3"));
    p.reject(document(selected_row("") + ',' + other_row(",\"image_agreements\":[" + list + "," + agreement("31337") + "]"), "3"));
    // Duplicate decoded members, misspelling and unsupported nesting elsewhere in a row.
    for (const auto* extra : {",\"image_agreements\":[],\"image_\\u0061greements\":[]",
                              ",\"image_agreements\":[],\"image_agreements\":[]", ",\"image_agreement\":[]",
                              ",\"Image_agreements\":[]", ",\"width\":{}", ",\"width\":[]", ",\"timestamp_domain\":[]",
                              ",\"profile_module\":[{\"product_id\":1,\"representation\":\"ieee754_binary32_le\"}]",
                              ",\"maximum_registered_buffers\":[16]"}) {
        p.reject(document(selected_row(extra), "3"));
        p.reject(document(selected_row("") + ',' + other_row(extra), "3"));
    }
    // Version 3 schema/version boundaries otherwise match version 2.
    p.reject(document(selected_row(agreements({"100"})), "3", "gige-mel.deployment.v3"), E::unsupported);
    p.reject(document(selected_row(agreements({"100"})), "3.0"));
    p.reject(document(selected_row(agreements({"100"})), "\"3\""));
    // Unknown versions parse rows with the version 1 member set (as before), so
    // the member itself is refused; without it the version is unsupported.
    p.reject(document(selected_row(agreements({"100"})), "4"));
    p.reject(document(selected_row(""), "4"), E::unsupported);
    p.reject(document(selected_row(agreements({"100"})) + ',' + row("camera-test-\\u0061"), "3"));
    p.reject(document(selected_row(agreements({"100"})) + ',' + row("syntheti\\u0063"), "3"));
    // Versions 1 and 2 keep rejecting the member, even when empty, in any row.
    for (const auto* version : {"1", "2"}) {
        p.reject(document(selected_row(",\"image_agreements\":[]"), version));
        p.reject(document(selected_row(agreements({"100"})), version));
        p.reject(document(selected_row("") + ',' + other_row(agreements({"100"})), version));
    }
}

// Structurally invalid snapshots fail before any backend factory runs; a
// valid list binds offline and is carried into the selected session.
void no_construction(const File& file) {
    // Own catalog: the backend's id() must equal its registration name, and the
    // shared catalog's "recording" entry captured counters that are now retired.
    Calls calls;
    auto composed = s::make_synthetic_catalog();
    CHECK(composed);
    auto& catalog = composed.value();
    CHECK(catalog.register_backend("recording", std::string(s::mono_free_running_v1),
        [&]() -> std::shared_ptr<b::ICameraBackend> { return std::make_shared<RecordingBackend>(calls); }));
    const auto chosen = row("camera-test-a", "recording", "mono_free_running_v1", "exact", agreements({"100"}));
    const auto peer = [](std::string_view extra) { return row("other", "recording", "mono_free_running_v1", "x", extra); };
    for (const auto& text : {
             document(chosen + ',' + peer(agreements({"1", "1"})), "3"),
             document(peer(",\"image_agreements\":[{}]") + ',' + chosen, "3"),
             document(chosen + ',' + peer(",\"image_agreements\":[" + agreement("1.5") + "]"), "3"),
             document(row("camera-test-a", "recording", "mono_free_running_v1", "exact",
                          ",\"image_agreements\":[" + agreement("1", "\"IEEE754_binary32_le\"") + "]"), "3"),
             document(chosen, "2")}) {
        file.replace(text);
        CHECK(!s::resolve_deployment(catalog, file.path(), "camera-test-a"));
        CHECK(!s::make_deployment_manager(catalog, file.path(), "camera-test-a"));
        CHECK(calls.created == 0 && calls.opened == 0 && calls.enumerated == 0);
    }
    file.replace(document(chosen + ',' + peer(agreements({"300"})), "3"));
    auto bound = s::resolve_deployment(catalog, file.path(), "camera-test-a");
    CHECK(bound && bound.value().image_agreements.size() == 1 && bound.value().image_agreements[0].product.value == 100 &&
          bound.value().image_agreements[0].expected == b::float32);
    CHECK(calls.created == 1 && calls.opened == 0 && calls.enumerated == 0);
    // Composition creates a manager without device I/O; init then opens once.
    auto manager = s::make_deployment_manager(catalog, file.path(), "camera-test-a");
    CHECK(manager && calls.created == 2 && calls.opened == 0 && calls.enumerated == 0);
    auto control = ir::getControl("camera-test-a", manager.value());
    CHECK(control && control->init("") == ir::Return::Fail && calls.opened == 1 && calls.opened_id == "exact");
}

// The exported common getAPI_Manager composes a version 3 row through the same
// agreement-preserving function. The built-in synthetic singleton is Mono8
// product 0, so any agreement must be refused at init; had the factory
// discarded the list (two-argument overload), these inits would succeed.
void common_factory(const File& file) {
    CHECK(::setenv(s::deployment_config_env, file.path().c_str(), 1) == 0);
    const auto init = [&](const std::string& extra) {
        file.replace(document(selected_row(extra), "3"));
        auto manager = getAPI_Manager("camera-test-a");
        CHECK(manager);
        auto control = ir::getControl("camera-test-a", manager);
        CHECK(control && control->getCapabilities().empty());
        const auto result = control->init("");
        CHECK(result == ir::Return::Success || control->getCapabilities().empty());
        return std::pair{result, gige_mel::provider_statistics(manager).last_error};
    };
    CHECK(init("").first == ir::Return::Success);
    CHECK(init(",\"image_agreements\":[]").first == ir::Return::Success);
    for (const auto& extra : {agreements({"0"}), agreements({"100"}), agreements({"0", "100"})}) {
        const auto [result, error] = init(extra);
        CHECK(result == ir::Return::Fail && error.find("unknown or mismatched Float32 publication agreement") != std::string::npos);
    }
    file.replace(document(selected_row(agreements({"1", "1"})), "3"));
    CHECK(!getAPI_Manager("camera-test-a"));
    CHECK(::unsetenv(s::deployment_config_env) == 0);
}

// The same composition over the explicit SDK-free mixed fixture (Float32
// product 100 and Mono16 product 300) through an injected test catalog.
void mixed_fixture(const File& file) {
    s::BackendCatalog catalog;
    CHECK(catalog.register_backend("synthetic-mixed", std::string(s::mono_free_running_v1),
                                   [] { return b::make_synthetic_mixed_image_backend(); }));
    const auto compose = [&](std::string_view extra) {
        file.replace(document(row("camera-test-a", "synthetic-mixed", "mono_free_running_v1", "synthetic-mixed-0", extra), "3"));
        auto manager = s::make_deployment_manager(catalog, file.path(), "camera-test-a");
        CHECK(manager);
        auto control = ir::getControl("camera-test-a", manager.value());
        CHECK(control);
        const auto result = control->init("");
        if (result != ir::Return::Success) CHECK(control->getCapabilities().empty());
        return std::pair{result, control->getCapabilities().size()};
    };
    CHECK((compose(agreements({"100"})) == std::pair{ir::Return::Success, std::size_t{4}}));
    for (const auto& extra : {std::string{}, std::string{",\"image_agreements\":[]"}, agreements({"300"}),
                              agreements({"100", "300"}), agreements({"100", "200"}), agreements({"0"})})
        CHECK(compose(extra).first == ir::Return::Fail);
}
} // namespace deployment_v3
