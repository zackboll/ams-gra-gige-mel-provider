namespace optical_tests {

template<class T> using Callback = std::function<void(ir::Channel&, const T*)>;
using M = ir::ChannelMetadataCapabilityType;
using R = ir::Return;
using Defects = Callback<ir::BadPixelList>;
using State = b::StaticDefectListState;

std::shared_ptr<rm::Recording> fixed_rasters() {
    auto recording = std::make_shared<rm::Recording>();
    for (auto& p : recording->declaration.products) p.configuration.offset_x = p.configuration.offset_y = 0;
    return recording;
}

b::StaticDefectList facts(const rm::Recording& fixture, b::ImageProductId id,
                         State state, std::span<const b::StaticDefectPixel> entries = {}) {
    const auto& p = *std::ranges::find(fixture.declaration.products, id, &b::ImageProductDescriptor::id);
    return {id, p.configuration, p.representation, state, entries};
}

bool advertised(const ir::ChannelCapability& cap) {
    return cap.getChannelMetadataCapabilities().contains(M::BadPixelList);
}

bool exact(const ir::BadPixelList* value, std::span<const b::StaticDefectPixel> expected) {
    if (!value || value->getBadPixelCount() != expected.size() || value->getBadPixelList().size() != expected.size() ||
        value->getSize() != expected.size() * sizeof(ir::BadPixel)) return false;
    for (std::size_t i = 0; i != expected.size(); ++i) {
        const auto& actual = value->getBadPixelList()[i];
        if (actual.getRow() != expected[i].row || actual.getCol() != expected[i].column ||
            actual.getReason() != ir::BadPixelReason::Unknown) return false;
    }
    return true;
}

template<class T> void rejected(ir::ImageChannel& channel, ir::Return expected) {
    CHECK(channel.registerMetadataCallback(Callback<T>{}) == expected);
    const auto sentinel = std::make_shared<int>(0);
    CHECK(channel.registerMetadataCallback(Callback<T>{[sentinel](auto&, auto*) { ++*sentinel; }}) == expected);
    CHECK(*sentinel == 0 && sentinel.use_count() == 1);
}

void unsupported(ir::ImageChannel& channel, ir::Return expected) {
    rejected<ir::OpticalDistortionMap>(channel, expected);
    rejected<ir::LineOfSightQuaternion>(channel, expected);
    rejected<ir::LOS3D_KinematicsType>(channel, expected);
}

void closing_control() {
    Gate stop;
    auto fixture = fixed_rasters();
    fixture->stop_hook = [&] { try { stop.block(); } catch (...) {} };
    Session s(fixture);
    CHECK(s.control->init("") == R::Success);
    auto listener = std::make_shared<Listener>();
    auto first = s.image(100, listener);
    auto second = s.image(300, listener, false);
    CHECK(first->enable() == R::Success);
    const std::weak_ptr<ir::Control> owner = s.control;
    std::future<void> retirement;
    struct Release { Gate& gate; ~Release() { gate.open(); } } release{stop};
    retirement = std::async(std::launch::async, [control = std::move(s.control)]() mutable { control.reset(); });
    stop.wait(); // Control cannot have reached retirement of the second Image.
    CHECK(owner.expired());
    unsupported(*second, R::Fail);
    rejected<ir::BadPixelList>(*second, R::Fail);
    CHECK(retirement.wait_for(0ns) == std::future_status::timeout);
    stop.open();
    CHECK(retirement.wait_for(3s) == std::future_status::ready);
    retirement.get();
}

int run_lifecycle() try {
    Session a, b;
    CHECK(a.control->init("") == ir::Return::Success && b.control->init("") == ir::Return::Success);
    const auto listener = std::make_shared<Listener>();
    const auto first = a.image(100, listener, false);
    const auto other = b.image(100, listener, false);
    unsupported(*first, ir::Return::NotSupported);
    bool reentry_checked = false;
    CHECK(first->registerMetadataCallback(Callback<ir::NavigationReportResp>{[&](auto&, auto*) {
        unsupported(*first, ir::Return::Fail);
        unsupported(*other, ir::Return::Fail);
        reentry_checked = true;
    }}) == ir::Return::Success);
    CHECK(static_cast<bool>(first->send(navigation_test_data(1ns)).get()));
    CHECK(reentry_checked);
    CHECK(a.control->detachChannel(first) == ir::Return::Success);
    unsupported(*first, ir::Return::Fail);
    const auto replacement = a.image(100, listener, false);
    unsupported(*replacement, ir::Return::NotSupported);
    a.manager.reset();
    unsupported(*replacement, ir::Return::NotSupported);
    a.control.reset();
    unsupported(*replacement, ir::Return::Fail);
    b.control.reset();
    unsupported(*other, ir::Return::Fail);
    CHECK(!ownership(a, 0).starts && !ownership(b, 0).starts && !a.recording->applies && !b.recording->applies);
    closing_control();
    return 0;
} catch (const std::exception& error) {
    std::cerr << "optical lifecycle: " << error.what() << '\n';
    return 1;
}

void product_snapshots() {
    auto fixture = fixed_rasters();
    std::array<b::StaticDefectPixel, 2> source{{{4, 7}, {0, 1}}};
    const auto expected = source;
    const std::array<b::StaticDefectPixel, 1> sibling{{{2, 0}}};
    std::vector<b::ImageProductId> queried;
    fixture->static_defects = [&](auto id) {
        queried.push_back(id);
        if (id.value == 100) return facts(*fixture, id, State::populated, source);
        if (id.value == 300) return facts(*fixture, id, State::populated, sibling);
        return facts(*fixture, id, State::unknown);
    };
    queried.reserve(3);
    Session s(fixture);
    CHECK(s.control->init("") == R::Success);
    CHECK((queried == std::vector<b::ImageProductId>{{100}, {300}, {200}}));
    source[0].row = 99; // Fixture fault after admission: provider must own its copy.
    auto listener = std::make_shared<Listener>();
    listener->retain = true;
    const auto entered = std::make_shared<std::promise<void>>();
    auto delivered = entered->get_future();
    listener->hook = [entered] { entered->set_value(); };
    const auto first = s.image(100, listener);
    const auto second = s.image(300, std::make_shared<Listener>());
    const auto missing = s.image(200, listener, false);
    CHECK(advertised(s.cap(ir::ChannelType::IRSTImage, 100)) && advertised(first->getCapabilities()));
    CHECK(advertised(s.cap(ir::ChannelType::IRSTImage, 300)) && advertised(second->getCapabilities()));
    CHECK(!advertised(s.cap(ir::ChannelType::IRSTImage, 200)) && !advertised(missing->getCapabilities()));
    for (const auto& cap : s.control->getCapabilities()) {
        if (cap.getChannelTypes().front() != ir::ChannelType::IRSTImage) CHECK(!advertised(cap));
        for (auto unsupported : {M::OpticalDistortionMap, M::LineOfSightQuaternion, M::LOS3DKinematicsType})
            CHECK(!cap.getChannelMetadataCapabilities().contains(unsupported));
    }
    CHECK(first->registerMetadataCallback(Defects{}) == R::BadPointer);
    unsigned first_calls = 0, second_calls = 0;
    bool valid = false;
    const auto caller = std::this_thread::get_id();
    CHECK(first->registerMetadataCallback(Defects{[&](auto& channel, auto* list) {
        ++first_calls;
        valid = caller == std::this_thread::get_id() && &channel == first.get() && exact(list, expected);
        CHECK(valid);
        auto copy = *list;
        copy.setSize(0);
        copy.setBadPixelList({});
        CHECK(exact(list, expected));
        throw std::runtime_error("fixture callback throws after validating its snapshot");
    }}) == R::Success);
    CHECK(valid && first_calls == 1 && second_calls == 0 && s.stats().callback_failures == 1);
    CHECK(first->registerMetadataCallback(Defects{[](auto&, auto*) {}}) == R::Fail);
    navigation_tests::check_no_device_work(s);
    CHECK(first->enable() == R::Success);
    CHECK(second->enable() == R::Success);
    rm::deliver(fixture, {100}, 1);
    CHECK(delivered.wait_for(3s) == std::future_status::ready);
    const auto frame = listener->at(0);
    CHECK(frame.held && frame.bytes.size() == 40);
    CHECK(second->registerMetadataCallback(Defects{[&](auto& channel, auto* list) {
        ++second_calls;
        CHECK(&channel == second.get() && exact(list, sibling));
    }}) == R::Success);
    rejected<ir::BadPixelList>(*missing, R::NotSupported);
    CHECK(first_calls == 1 && second_calls == 1 && s.stats().callback_failures == 1);
    CHECK(second->disable() == R::Success);
    CHECK(first->disable() == R::Success && ownership(s, 0).starts == 1 && !ownership(s, 1).starts);
    CHECK(std::memcmp(frame.bytes.data(), frame.held->getImageAddress(), frame.bytes.size()) == 0);
    CHECK(frame.held->release() == R::Success);
    CHECK(!fixture->reads && !fixture->applies && queried.size() == 3);
    CHECK(s.control->detachChannel(first) == R::Success);
    auto replacement = s.image(100, listener, false);
    valid = false;
    CHECK(replacement->registerMetadataCallback(Defects{[&](auto& channel, auto* list) {
        valid = &channel == replacement.get() && exact(list, expected);
    }}) == R::Success);
    CHECK(valid && first_calls == 1);
}

void invalid_sources() {
    using Row = std::pair<const char*, std::function<void(rm::Recording&, b::StaticDefectList&)>>;
    const std::array<b::StaticDefectPixel, 2> duplicate{{{0, 1}, {0, 1}}};
    const std::array<b::StaticDefectPixel, 1> row{{{5, 0}}}, column{{{0, 8}}},
        huge{{{UINT32_MAX, UINT32_MAX}}}, reason{{{0, 1, static_cast<b::StaticDefectReason>(42)}}};
    const std::vector<b::StaticDefectPixel> too_many(b::max_static_defect_pixels + 1);
    const Row cases[]{
        {"wrong product", [](auto&, auto& x) { x.product = {300}; }},
        {"wrong dimensions", [](auto&, auto& x) { ++x.configuration.width; }},
        {"wrong exposure identity", [](auto&, auto& x) { x.configuration.exposure += 1ns; }},
        {"wrong representation", [](auto&, auto& x) { x.representation = b::mono16; }},
        {"nonzero offset", [](auto& r, auto& x) { r.declaration.products.front().configuration.offset_x = x.configuration.offset_x = 1; }},
        {"row", [&](auto&, auto& x) { x.pixels = row; }},
        {"column", [&](auto&, auto& x) { x.pixels = column; }},
        {"coordinate limit", [&](auto&, auto& x) { x.pixels = huge; }},
        {"reason", [&](auto&, auto& x) { x.pixels = reason; }},
        {"duplicates", [&](auto&, auto& x) { x.pixels = duplicate; }},
        {"allocation bound", [&](auto&, auto& x) { x.pixels = too_many; }},
        {"populated without entries", [](auto&, auto& x) { x.pixels = {}; }},
        {"known empty with entries", [](auto&, auto& x) { x.state = State::known_empty; }},
        {"unknown", [](auto&, auto& x) { x.state = State::unknown; x.pixels = {}; }},
        {"unknown enum", [](auto&, auto& x) { x.state = static_cast<State>(42); }},
    };
    for (const auto& [name, alter] : cases) {
        auto fixture = fixed_rasters();
        const std::array<b::StaticDefectPixel, 1> pixel{{{0, 0}}};
        auto invalid = facts(*fixture, {100}, State::populated, pixel);
        alter(*fixture, invalid);
        fixture->static_defects = [&](auto id) {
            return id.value == 100 ? invalid : facts(*fixture, id, State::unknown);
        };
        Session s(fixture);
        try {
            CHECK(s.control->init("") == R::Success);
            auto image = s.image(100, std::make_shared<Listener>());
            CHECK(!advertised(s.cap(ir::ChannelType::IRSTImage, 100)) && !advertised(image->getCapabilities()));
            rejected<ir::BadPixelList>(*image, R::NotSupported);
            navigation_tests::check_no_device_work(s);
            CHECK(image->enable() == R::Success && image->disable() == R::Success);
        } catch (const std::exception& error) { throw std::runtime_error(std::string(name) + ": " + error.what()); }
    }
    for (bool with_companion : {false, true}) {
        auto fixture = fixed_rasters();
        if (with_companion) fixture->static_defects = [&](auto id) { return facts(*fixture, id, State::unknown); };
        Session s(fixture);
        CHECK(s.control->init("") == R::Success);
        for (auto id : {100u, 300u, 200u}) {
            auto image = s.image(id, std::make_shared<Listener>(), false);
            CHECK(!advertised(s.cap(ir::ChannelType::IRSTImage, id)) && !advertised(image->getCapabilities()));
            rejected<ir::BadPixelList>(*image, R::NotSupported);
        }
        navigation_tests::check_no_device_work(s);
    }
}

void drain_and_replace() {
    auto fixture = fixed_rasters();
    fixture->static_defects = [&](auto id) { return facts(*fixture, id, State::known_empty); };
    Session s(fixture);
    CHECK(s.control->init("") == R::Success);
    auto listener = std::make_shared<Listener>();
    auto old = s.image(100, listener, false);
    auto other = s.image(300, listener, false);
    Session cross(fixture);
    CHECK(cross.control->init("") == R::Success);
    const auto cross_image = cross.image(100, listener, false);
    Gate dispatch, consumer;
    enum class DetachProgress { draining, completed };
    struct DetachObservation {
        std::promise<DetachProgress> signal;
        bool draining{}; // written and read only by the detach worker
    } observation;
    auto detach_progress = observation.signal.get_future();
    using Point = gige_mel::test_seams::ConfigurationResponsePoint;
    bool barrier_failed = false, exact_payload = false, exact_on_exit = false;
    unsigned calls = 0;
    std::future<R> registration, detach, independent_op;
    struct Release {
        Gate& dispatch;
        Gate& consumer;
        ~Release() { dispatch.open(); consumer.open(); }
    } release{dispatch, consumer};
    registration = std::async(std::launch::async, [&] {
        auto hook_context = std::pair{&dispatch, &barrier_failed};
        gige_mel::test_seams::set_configuration_response_hook([](auto point, void* arg) noexcept {
            if (point != Point::bad_pixel_before_dispatch) return;
            const auto [gate, failed] = *static_cast<std::pair<Gate*, bool*>*>(arg);
            try { gate->block(); } catch (...) { *failed = true; }
        }, &hook_context);
        const auto result = old->registerMetadataCallback(Defects{[&](auto& channel, auto* list) {
            ++calls;
            exact_payload = &channel == old.get() && exact(list, {});
            rejected<ir::BadPixelList>(*other, R::Fail);
            rejected<ir::BadPixelList>(*cross_image, R::Fail);
            consumer.block();
            exact_on_exit = exact(list, {});
        }});
        gige_mel::test_seams::set_configuration_response_hook(nullptr, nullptr);
        return result;
    });
    dispatch.wait(); // reservation point passed, but consumer not yet entered
    independent_op = std::async(std::launch::async, [&] { return other->disable(); });
    CHECK(independent_op.wait_for(2s) == std::future_status::ready); // operation lock not held by dispatch
    CHECK(independent_op.get() == R::Success);
    detach = std::async(std::launch::async, [&] {
        gige_mel::test_seams::set_configuration_response_hook([](auto point, void* context) noexcept {
            if (point != Point::detach_waiting) return;
            auto& progress = *static_cast<DetachObservation*>(context);
            progress.draining = true;
            progress.signal.set_value(DetachProgress::draining);
        }, &observation);
        const auto result = s.control->detachChannel(old);
        gige_mel::test_seams::set_configuration_response_hook(nullptr, nullptr);
        if (!observation.draining) observation.signal.set_value(DetachProgress::completed);
        return result;
    });
    const bool observed = detach_progress.wait_for(2s) == std::future_status::ready;
    const bool draining = observed && detach_progress.get() == DetachProgress::draining;
    const bool detach_pending = detach.wait_for(0ns) == std::future_status::timeout;
    dispatch.open();
    // For the deferred-admission control, detach has already returned. It is
    // correct for ordinary dispatch not to enter the consumer on that path.
    const bool consumer_entered = draining && consumer.waiting.wait_for(2s) == std::future_status::ready;
    const bool detach_pending_in_consumer = detach.wait_for(0ns) == std::future_status::timeout;
    consumer.open();
    CHECK(registration.wait_for(3s) == std::future_status::ready && registration.get() == R::Success);
    CHECK(detach.wait_for(3s) == std::future_status::ready && detach.get() == R::Success);
    CHECK(observed && !barrier_failed && s.stats().callback_failures == 0);
    rejected<ir::BadPixelList>(*old, R::Fail);
    if (!draining) {
        CHECK(calls == 0); // ordinary dispatch must have suppressed a retired attachment
        throw std::runtime_error("reservation violation: detach completed before dispatch; callback suppressed; workers joined");
    }
    CHECK(detach_pending && consumer_entered && detach_pending_in_consumer && calls == 1 && exact_payload && exact_on_exit);
    auto replacement = s.image(100, listener, false);
    bool correct = false;
    CHECK(replacement->registerMetadataCallback(Defects{[&](auto& channel, auto* list) {
        correct = &channel == replacement.get() && exact(list, {});
    }}) == R::Success);
    CHECK(correct);
}

void timing_profile_excluded() {
    auto fixture = fixed_rasters();
    auto timing = std::make_shared<rm::Timing>();
    unsigned queries = 0;
    fixture->static_defects = [&](auto id) {
        ++queries;
        return facts(*fixture, id, State::known_empty);
    };
    Session s("routing", fixture, gige_mel::make_api_manager({.instance = "routing", .device_id = "recording"},
        std::make_shared<rm::Backend>(fixture, timing)));
    CHECK(s.control->init("") == R::Success);
    auto image = s.image(100, std::make_shared<Listener>(), false);
    CHECK(queries == 0 && !advertised(image->getCapabilities()) && !timing->applies);
    rejected<ir::BadPixelList>(*image, R::NotSupported);
}

int run_static_defects() try {
    invalid_sources();
    product_snapshots();
    drain_and_replace();
    timing_profile_excluded();
    return 0;
} catch (const std::exception& error) {
    std::cerr << "static defects: " << error.what() << '\n';
    return 1;
}

} // namespace optical_tests