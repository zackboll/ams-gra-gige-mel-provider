// GIGE-MEL-DEPLOY-003: version 3 deployment agreements through the factories'
// own typed composition (selection::make_deployment_manager, which calls
// make_session_manager and so the three-argument make_api_manager). Included
// by provider_multistream_tests.cpp after its fixtures; uses its Session,
// Listener, check_cap, check_pixels, ownership and eventually helpers.

namespace deployment_agreements {
namespace df = deployment_fixture;
namespace sel = gige_mel::selection;

std::string recording_row(std::string_view name, std::string_view extra) {
    return df::row(name, "recording-multistream", "mono_free_running_v1", "recording-0", extra);
}

// Injected test catalog only: no production catalog entry is added. Each
// recording selection constructs a fresh Recording declaring `next`.
struct Fixture {
    df::File file;
    sel::BackendCatalog catalog;
    b::StreamTopology next{rm::mixed_topology()};
    std::shared_ptr<rm::Recording> shared; // when set, models reopening one device
    std::vector<std::shared_ptr<rm::Recording>> made;
    Fixture() {
        CHECK(catalog.register_backend("recording-multistream", std::string(sel::mono_free_running_v1),
            [this]() -> std::shared_ptr<b::ICameraBackend> {
                auto r = shared;
                if (!r) {
                    r = std::make_shared<rm::Recording>();
                    r->declaration = next;
                }
                made.push_back(r);
                return std::make_shared<rm::Backend>(r);
            }));
        CHECK(catalog.register_backend("synthetic-mixed", std::string(sel::mono_free_running_v1),
                                       [] { return b::make_synthetic_mixed_image_backend(); }));
        CHECK(catalog.register_backend("synthetic", std::string(sel::mono_free_running_v1), [] {
            b::SyntheticOptions options; // Float32 singleton: product 0
            options.representation = b::float32;
            options.initial_configuration.width = 13;
            options.initial_configuration.height = 3;
            return b::make_synthetic_backend(options);
        }));
    }
    void write(const std::string& rows, std::string_view version = "3") const { file.replace(df::document(rows, version)); }
    Session compose(const std::string& name, bool recording = true) {
        const auto before = made.size();
        const unsigned opens = shared ? shared->opens.load() : 0u;
        auto manager = sel::make_deployment_manager(catalog, file.path(), name);
        if (!manager) throw std::runtime_error("deployment composition failed: " + manager.error().message);
        CHECK(made.size() == before + (recording ? 1 : 0));
        if (recording) CHECK(made.back()->opens == opens); // no device I/O before init
        return Session(name, recording ? made.back() : nullptr, std::move(manager).value());
    }
};

struct Attached {
    std::shared_ptr<ir::ImageChannel> channel;
    std::shared_ptr<ir::Buffer> buffer;
    const std::byte* memory{};
};

// Attach one product with one caller-owned registered destination.
Attached attach(Session& s, unsigned product, const std::shared_ptr<Listener>& listener) {
    auto channel = s.image(product, listener, false);
    const auto size = static_cast<std::size_t>(channel->getCapabilities().getBufferSize());
    auto& memory = s.storage.emplace_back(size);
    auto buffer = s.buffer(memory.data(), size);
    CHECK(channel->registerBuffer(buffer) == ir::Return::Success);
    return {channel, buffer, memory.data()};
}

void teardown(Session& s, std::vector<Attached>& attached) {
    for (auto& a : attached) CHECK(a.channel->disable() == ir::Return::Success);
    for (auto& a : attached) CHECK(a.channel->unregisterBuffer(a.buffer) == ir::Return::Success);
    for (auto& a : attached) CHECK(s.control->detachChannel(a.channel) == ir::Return::Success);
    attached.clear();
    if (s.recording) for (unsigned i = 0; i < 2; ++i) {
        CHECK(!ownership(s, i).live);
        CHECK(s.recording->sources[i].held_leases == 0);
    }
}

// The recorded frame is exactly what lies in this product's own destination.
void in_own_destination(const Frame& frame, const Attached& a) {
    CHECK(std::equal(frame.bytes.begin(), frame.bytes.end(), a.memory));
}

void expect_rejected(Session& s, unsigned attempts = 1) {
    for (unsigned attempt = 1; attempt <= attempts; ++attempt) {
        CHECK(s.control->init("") == ir::Return::Fail && s.control->getCapabilities().empty());
        CHECK(s.stats().last_error.find("Float32 publication agreement") != std::string::npos);
        if (s.recording) {
            CHECK(s.recording->opens == attempt && s.recording->closes == attempt);
            for (unsigned i = 0; i < 2; ++i) CHECK(ownership(s, i).starts == 0 && !ownership(s, i).live);
        }
    }
}

// Two Float32 products and one Mono16 product: full MEL lifecycle, exact
// identities, packed payloads, bit-exact binary32 and no cross-delivery.
void two_float32_and_mono16() {
    Fixture f;
    f.write(recording_row("two-color", df::agreements({"200", "100"})));
    auto s = f.compose("two-color");
    CHECK(s.control->init("") == ir::Return::Success && s.recording->opens == 1);
    const auto type = ir::ChannelType::IRSTImage;
    CHECK(std::ranges::count_if(s.control->getCapabilities(), [=](const auto& c) {
        return c.getChannelTypes() == std::vector{type}; }) == 3);
    check_cap(s.cap(type, 100), 13, 3, 32, 52);
    check_cap(s.cap(type, 200), 13, 3, 32, 52);
    check_cap(s.cap(type, 300), 9, 4, 16, 18);
    std::set<std::array<std::uint8_t, mel::UUID_SIZE>> uuids;
    for (const unsigned id : {100u, 200u, 300u}) {
        std::array<std::uint8_t, mel::UUID_SIZE> uuid{0x49};
        for (unsigned i = 0; i < 4; ++i) uuid[uuid.size() - 1 - i] = static_cast<std::uint8_t>(id >> (8 * i));
        CHECK(s.cap(type, id).getChanID().getUUID() == uuid && uuids.insert(uuid).second);
    }
    auto red = std::make_shared<Listener>(), blue = std::make_shared<Listener>(), raw = std::make_shared<Listener>();
    red->retain = true; // hold the first product-100 destination across Stop
    std::vector<Attached> a{attach(s, 100, red), attach(s, 200, blue), attach(s, 300, raw)};
    CHECK(a[0].memory != a[1].memory && a[1].memory != a[2].memory && a[0].memory != a[2].memory);
    for (auto& x : a) CHECK(x.channel->enable() == ir::Return::Success);
    CHECK(ownership(s, 0).starts == 1 && ownership(s, 1).starts == 1);
    rm::deliver(s.recording, {100}, 41);
    rm::deliver(s.recording, {300}, 41);
    rm::deliver(s.recording, {200}, 41);
    red->wait(1); blue->wait(1); raw->wait(1);
    rm::deliver(s.recording, {300}, 42);
    raw->wait(2);
    const auto r = red->at(0), z = blue->at(0), m = raw->at(0);
    CHECK(red->count() == 1 && blue->count() == 1 && raw->count() == 2); // no cross-product delivery
    CHECK(r.header.getFrameID() == 41 && z.header.getFrameID() == 41 && m.header.getFrameID() == 41);
    CHECK(r.bytes.size() == 156 && z.bytes.size() == 156 && m.bytes.size() == 72); // packed, not 57/22-byte native rows
    check_pixels(r, 13, 3, 4, [](auto x, auto y, auto id) {
        return float32_fixture::bits[(x + 3 * y + id) % float32_fixture::bits.size()]; });
    check_pixels(z, 13, 3, 4, [](auto x, auto y, auto id) {
        return float32_fixture::bits[(x + 3 * y + id + 5) % float32_fixture::bits.size()]; });
    check_pixels(m, 9, 4, 2, [](auto x, auto y, auto id) { return rm::sample({300}, id, x, y); });
    check_pixels(raw->at(1), 9, 4, 2, [](auto x, auto y, auto id) { return rm::sample({300}, id, x, y); });
    // Signed zero, subnormal, infinities and NaN payloads were present unchanged.
    std::set<std::uint32_t> seen;
    for (std::size_t i = 0; i < r.bytes.size(); i += 4) seen.insert(float32_fixture::load(r.bytes.data() + i));
    for (const auto special : {0x80000000u, 0x00000001u, 0x7f800000u, 0xff800000u, 0x7fc12345u}) CHECK(seen.contains(special));
    // Product 300 received two frames into its single slot; the latest is resident.
    in_own_destination(r, a[0]); in_own_destination(z, a[1]); in_own_destination(raw->at(1), a[2]);
    CHECK(r.held && r.held->getImageAddress() == a[0].memory);
    CHECK(a[0].channel->disable() == ir::Return::Success);
    in_own_destination(r, a[0]); // retained bytes survive Stop until release
    CHECK(r.held->release() == ir::Return::Success);
    red->retain = false;
    CHECK(a[0].channel->enable() == ir::Return::Success);
    rm::deliver(s.recording, {100}, 43);
    red->wait(2);
    CHECK(red->at(1).header.getFrameID() == 43);
    teardown(s, a);
    const auto stats = s.stats();
    CHECK(stats.delivered_frames == 5 && stats.rejected_frames == 0 && stats.dropped_no_buffer == 0);
}

// One agreed Float32 product and an unaffected Mono16 product in the
// explicit synthetic mixed fixture, delivered by its own worker threads.
void one_float32_and_mono16() {
    Fixture f;
    f.write(df::row("mixed", "synthetic-mixed", "mono_free_running_v1", "synthetic-mixed-0", df::agreements({"100"})));
    auto s = f.compose("mixed", false);
    CHECK(s.control->init("") == ir::Return::Success);
    check_cap(s.cap(ir::ChannelType::IRSTImage, 100), 13, 3, 32, 52);
    check_cap(s.cap(ir::ChannelType::IRSTImage, 300), 9, 4, 16, 18);
    auto fp = std::make_shared<Listener>(), raw = std::make_shared<Listener>();
    std::vector<Attached> a{attach(s, 100, fp), attach(s, 300, raw)};
    for (auto& x : a) CHECK(x.channel->enable() == ir::Return::Success);
    fp->wait(2); raw->wait(2);
    for (auto& x : a) CHECK(x.channel->disable() == ir::Return::Success);
    // Independent oracle: the shared binary32 sample list, not the generator.
    check_pixels(fp->at(0), 13, 3, 4, [](auto x, auto y, auto id) {
        return float32_fixture::bits[(x + 3 * y + id) % float32_fixture::bits.size()]; });
    const std::uint16_t words[]{0, 1, 0xff, 0x100, 0xfff, 0x1000, 0x7fff, 0x8000, 0xfffe, 0xffff};
    check_pixels(raw->at(0), 9, 4, 2, [&](auto x, auto y, auto id) { return words[(x + 3 * y + id) % 10]; });
    CHECK(fp->at(0).worker != raw->at(0).worker);
    teardown(s, a);
}

// The legacy singleton is product 0; a Float32 singleton is admitted only with
// that agreement, and is delivered through the reserved singleton identity.
void singleton_product_zero() {
    Fixture f;
    f.write(df::row("single", "synthetic", "mono_free_running_v1", "synthetic-0", df::agreements({"0"})) + ',' +
            df::row("single-none", "synthetic", "mono_free_running_v1", "synthetic-0", "") + ',' +
            df::row("single-wrong", "synthetic", "mono_free_running_v1", "synthetic-0", df::agreements({"1"})));
    {
        auto s = f.compose("single", false);
        CHECK(s.control->init("") == ir::Return::Success);
        const ir::ChannelCapability* image = nullptr;
        for (const auto& c : s.control->getCapabilities())
            if (c.getChannelTypes() == std::vector{ir::ChannelType::IRSTImage}) image = &c;
        CHECK(image && image->getChanID().getDescriptiveLabel() == "single/image");
        CHECK(image->getBitDepth() == 32 && image->getWidth() == 13 && image->getHeight() == 3);
        auto listener = std::make_shared<Listener>();
        ir::Config cfg;
        cfg.setChannelType(ir::ChannelType::IRSTImage); cfg.setChanID(image->getChanID()); cfg.setImgLstnr(listener);
        auto channel = std::dynamic_pointer_cast<ir::ImageChannel>(s.control->attachChannel(cfg));
        CHECK(channel);
        const auto size = static_cast<std::size_t>(channel->getCapabilities().getBufferSize());
        CHECK(size == 156);
        auto buffer = s.buffer(size);
        CHECK(channel->registerBuffer(buffer) == ir::Return::Success && channel->enable() == ir::Return::Success);
        listener->wait(1);
        CHECK(channel->disable() == ir::Return::Success);
        check_pixels(listener->at(0), 13, 3, 4, [](auto x, auto y, auto id) {
            return float32_fixture::bits[(x + 3 * y + id) % float32_fixture::bits.size()]; });
        CHECK(channel->unregisterBuffer(buffer) == ir::Return::Success && s.control->detachChannel(channel) == ir::Return::Success);
    }
    for (const auto* name : {"single-none", "single-wrong"}) {
        auto s = f.compose(name, false);
        expect_rejected(s, 2);
    }
}

// Topology admission remains authoritative: structurally valid but wrong
// agreements fail init with no capabilities, receivers or delivery.
void topology_rejections() {
    Fixture f;
    const std::pair<const char*, std::string> cases[]{
        {"missing-200", df::agreements({"100"})}, {"missing-100", df::agreements({"200"})},
        {"none", ""}, {"empty", ",\"image_agreements\":[]"},
        {"unknown", df::agreements({"100", "200", "400"})}, {"mono16", df::agreements({"100", "200", "300"})},
        {"zero", df::agreements({"100", "200", "0"})}, {"only-integer", df::agreements({"300"})},
    };
    std::string rows;
    for (const auto& [name, extra] : cases) rows += (rows.empty() ? "" : ",") + recording_row(name, extra);
    f.write(rows);
    for (const auto& [name, extra] : cases) {
        auto s = f.compose(name);
        expect_rejected(s, 2);
    }
    // Integer-only topology (Mono8/Mono16/Mono12): empty list admits, any
    // nonempty list naming Mono8, Mono16 or an unknown product rejects.
    f.next = rm::topology();
    f.write(recording_row("int", "") + ',' + recording_row("int-empty", ",\"image_agreements\":[]") + ',' +
            recording_row("int-mono8", df::agreements({"100"})) + ',' + recording_row("int-mono16", df::agreements({"300"})) +
            ',' + recording_row("int-unknown", df::agreements({"7"})));
    for (const auto* name : {"int", "int-empty"}) {
        auto s = f.compose(name);
        CHECK(s.control->init("") == ir::Return::Success);
        check_cap(s.cap(ir::ChannelType::IRSTImage, 100), 8, 5, 8, 8);
        auto l = std::make_shared<Listener>();
        std::vector<Attached> a{attach(s, 100, l)};
        CHECK(a[0].channel->enable() == ir::Return::Success);
        rm::deliver(s.recording, {100}, 1);
        l->wait(1);
        check_pixels(l->at(0), 8, 5, 1, [](auto x, auto y, auto id) { return rm::sample({100}, id, x, y); });
        teardown(s, a);
    }
    for (const auto* name : {"int-mono8", "int-mono16", "int-unknown"}) {
        auto s = f.compose(name);
        expect_rejected(s, 2);
    }
}

// Independent managers and repeated creation: each manager owns its own
// agreement set and backend; a rejected peer cannot affect an admitted one.
void independent_managers() {
    Fixture f;
    f.write(recording_row("full", df::agreements({"100", "200"})) + ',' + recording_row("partial", df::agreements({"100"})));
    auto first = f.compose("full");
    auto second = f.compose("full");
    auto partial = f.compose("partial");
    CHECK(first.manager != second.manager && first.recording != second.recording);
    CHECK(partial.control->init("") == ir::Return::Fail && partial.control->getCapabilities().empty());
    CHECK(first.control->init("") == ir::Return::Success && second.control->init("") == ir::Return::Success);
    CHECK(partial.control->init("") == ir::Return::Fail); // retry keeps its own fixed set
    auto l1 = std::make_shared<Listener>(), l2 = std::make_shared<Listener>();
    std::vector<Attached> a1{attach(first, 200, l1)}, a2{attach(second, 200, l2)};
    CHECK(a1[0].channel->enable() == ir::Return::Success && a2[0].channel->enable() == ir::Return::Success);
    rm::deliver(first.recording, {200}, 7);
    rm::deliver(second.recording, {200}, 8);
    l1->wait(1); l2->wait(1);
    CHECK(l1->at(0).header.getFrameID() == 7 && l2->at(0).header.getFrameID() == 8);
    CHECK(a1[0].memory != a2[0].memory);
    in_own_destination(l1->at(0), a1[0]); in_own_destination(l2->at(0), a2[0]);
    CHECK(first.stats().delivered_frames == 1 && second.stats().delivered_frames == 1 && partial.stats().delivered_frames == 0);
    teardown(first, a1); teardown(second, a2);
}

// Atomic replacement before init, Control replacement within one manager, and
// failed initialization followed by clean reopening through a new manager.
void snapshot_and_control_replacement() {
    Fixture f;
    f.write(recording_row("camera", df::agreements({"100", "200"})));
    auto admitted = f.compose("camera");
    f.write(recording_row("camera", df::agreements({"100"})));        // atomic replacement after composition
    auto later = f.compose("camera");
    f.write(recording_row("camera", df::agreements({"1", "1"})));     // invalid snapshot before either init
    CHECK(!sel::make_deployment_manager(f.catalog, f.file.path(), "camera"));
    CHECK(admitted.control->init("") == ir::Return::Success);       // snapshot was read once, at creation
    expect_rejected(later);
    // Release Control and obtain a replacement: the manager's set is unchanged
    // and no deployment file is consulted (it is currently invalid).
    auto l = std::make_shared<Listener>();
    {
        std::vector<Attached> a{attach(admitted, 100, l)};
        CHECK(a[0].channel->enable() == ir::Return::Success);
        rm::deliver(admitted.recording, {100}, 3);
        l->wait(1);
        teardown(admitted, a);
    }
    admitted.control.reset();
    admitted.control = ir::getControl("camera", admitted.manager);
    CHECK(admitted.control && admitted.control->init("") == ir::Return::Success && admitted.recording->opens == 1);
    check_cap(admitted.cap(ir::ChannelType::IRSTImage, 200), 13, 3, 32, 52);
    // An uninitialized manager whose Control is replaced keeps its own set.
    later.control.reset();
    later.control = ir::getControl("camera", later.manager);
    CHECK(later.control);
    CHECK(later.control->init("") == ir::Return::Fail && later.recording->opens == 2 && later.recording->closes == 2);
    // Failed init, destruction, then clean reopening of the same device
    // through a new manager composed from a corrected snapshot.
    f.shared = later.recording;
    { auto doomed = std::move(later); }
    f.write(recording_row("camera", df::agreements({"200", "100"})));
    auto reopened = f.compose("camera");
    CHECK(reopened.recording == f.shared && reopened.recording->opens == 2);
    CHECK(reopened.control->init("") == ir::Return::Success && reopened.recording->opens == 3 && reopened.recording->closes == 2);
    auto r = std::make_shared<Listener>();
    std::vector<Attached> a{attach(reopened, 200, r)};
    CHECK(a[0].channel->enable() == ir::Return::Success);
    rm::deliver(reopened.recording, {200}, 9);
    r->wait(1);
    check_pixels(r->at(0), 13, 3, 4, [](auto x, auto y, auto id) {
        return float32_fixture::bits[(x + 3 * y + id + 5) % float32_fixture::bits.size()]; });
    teardown(reopened, a);
}

// Regression for the composition seam itself: the session's list must reach
// the three-argument overload. Composing the same SelectedSession without it
// (the former two-argument factory call) must not admit Float32 products.
void composition_preserves_agreements() {
    Fixture f;
    f.write(recording_row("seam", df::agreements({"100", "200"})));
    auto selected = sel::resolve_deployment(f.catalog, f.file.path(), "seam");
    CHECK(selected && selected.value().image_agreements.size() == 2);
    auto discarded = selected.value();
    discarded.image_agreements.clear(); // what discarding the parsed list would do
    auto recording = f.made.back();
    Session kept("seam", recording, sel::make_session_manager(std::move(selected).value()));
    CHECK(kept.control->init("") == ir::Return::Success);
    Session lost("seam", recording, sel::make_session_manager(std::move(discarded)));
    CHECK(lost.control->init("") == ir::Return::Fail && lost.control->getCapabilities().empty());
    CHECK(lost.stats().last_error.find("missing Float32 publication agreement") != std::string::npos);
}

int run() {
    const std::pair<const char*, void (*)()> tests[]{
        {"deployment v3: two Float32 products and Mono16, MEL lifecycle and exact payloads", two_float32_and_mono16},
        {"deployment v3: synthetic Float32/Mono16 fixture delivery", one_float32_and_mono16},
        {"deployment v3: singleton Float32 product 0", singleton_product_zero},
        {"deployment v3: missing, extra, integer and unknown agreements fail init", topology_rejections},
        {"deployment v3: independent and repeated managers", independent_managers},
        {"deployment v3: snapshot replacement, Control replacement and clean reopen", snapshot_and_control_replacement},
        {"deployment v3: composition forwards the agreement list", composition_preserves_agreements},
    };
    bool passed = true;
    for (const auto& [name, test] : tests) {
        try { test(); std::cout << "PASS " << name << '\n'; }
        catch (const std::exception& e) { std::cerr << "FAIL " << name << ": " << e.what() << '\n'; passed = false; }
    }
    if (!passed) return 1;
    std::cout << "DEPLOY003_AGREEMENTS_COMPLETE 7 scenarios\n";
    return 0;
}
} // namespace deployment_agreements
