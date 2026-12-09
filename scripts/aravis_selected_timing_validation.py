"""Bounded parser and evidence checks for completed Aravis selected timing v1."""

from collections import Counter
from dataclasses import dataclass
import json
import re


MAX_REPORT = 2 * 1024 * 1024
MAX_LINE = 4096
MAX_TRANSPORTS = 8
MAX_PAYLOADS = 32
MAX_PRODUCTS = 4
MAX_COMPONENTS = MAX_TRANSPORTS * MAX_PAYLOADS * MAX_PRODUCTS
MAX_RECORDS = 2 + MAX_TRANSPORTS * (MAX_PRODUCTS + MAX_PAYLOADS) + MAX_COMPONENTS
MAX_IDENTITY = 256
MAX_DEADLINE_MS = 10000
U32 = 2**32 - 1
U64 = 2**64 - 1
MAX_GVSP_CHANNEL = 2**16 - 1
SCHEMA = "gige-mel.aravis-selected-timing"
STAMP_FIELDS = ("sdk_buffer_timestamp_ns", "sdk_system_timestamp_ns")
LIMITS = dict(max_transports=MAX_TRANSPORTS, max_payloads_per_transport=MAX_PAYLOADS,
              max_components_per_payload=MAX_PRODUCTS, max_components=MAX_COMPONENTS,
              max_line_bytes=MAX_LINE, max_report_bytes=MAX_REPORT, max_identity_bytes=MAX_IDENTITY)
PROVENANCE = "parent SDK payload only; no component timing established"
PATHS = {"gige_vision": "unverified", "fake": "pinned_fake_fill_host_wall_clock", "other": "unverified"}
IDENTITY_FIELDS = {"DeviceVendorName", "DeviceModelName", "DeviceVersion", "DeviceFirmwareVersion"}
INDEPENDENT_STATISTICS = ("incomplete_frames", "timeout_count", "pool_starvation_events")
KEY_FIELDS = ("transport_id", "receiver_generation", "payload_occurrence")
CONFIG_FIELDS = ("width", "height", "offset_x", "offset_y", "frame_rate_hz", "exposure_ns")
REP_FIELDS = ("pfnc", "storage_bits", "significant_bits", "components_per_pixel",
              "encoding", "byte_order", "alignment", "layout")
# The serialized tuples from frame_policy.hpp and pixel_representation.hpp, not
# a pixel admission policy. No wire layout, device capabilities or bytes are inspected.
REPRESENTATIONS = {
    0x01080001: (8, 8, 1, 1, 1, 0, 0),     # Mono8
    0x01100005: (16, 12, 1, 1, 2, 1, 0),   # Mono12 unpacked
    0x01100007: (16, 16, 1, 1, 2, 0, 0),   # Mono16
    0x0120012f: (32, None, 1, 3, 2, 0, 0), # Mono32f
}
SESSION_TEXT = ("provider_version", "backend", "device_id", "profile_id", "compiled_sdk_version",
                "runtime_sdk_version", "interface", "native_device_type", "diagnostic_tick_frequency_read",
                "sdk_buffer_timestamp_source", "sdk_system_timestamp_source", "qualification_reason")
FIELDS = {
    "session": (*SESSION_TEXT, *LIMITS, "schema", "schema_version", "identity", "unavailable_identity_fields",
                "provider_source_revision", "diagnostic_tick_frequency_hz", "diagnostic_tick_frequency_status",
                "selected_transports", "configuration_generation", "requested_payloads_per_transport",
                "receive_deadline_ms", "timestamp_qualified"),
    "product": ("transport_id", "product_id", "configuration", "representation",
                "declared_source_stride", "declared_source_span"),
    "payload": (*KEY_FIELDS, *STAMP_FIELDS, "native_block_id", "native_channel", "payload_category",
                "raw_device_ticks", "actual_stream_timestamp_path", "product_ids", "timestamp_qualified"),
    "component": (*KEY_FIELDS, "product_id", "native_component_id", "native_component_namespace",
                  "configuration_generation", "configuration", "source_row_stride", "representation",
                  "timestamp_provenance", "descriptor_timestamp_valid", "timestamp_qualified"),
    "summary": ("transports", "products", "missing_payloads", "missing_logical_images", "deadline_outcome",
                "cleanup_outcome", "timestamp_qualified"),
}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def brief(value):
    return ascii(value[:64]) if isinstance(value, str) else (
        str(value) if type(value) is int and value.bit_length() <= 64 else type(value).__name__)


def fields(value, expected, label):
    require(isinstance(value, dict), f"{label}: expected an object")
    absent = set(expected) - value.keys()
    extra = value.keys() - set(expected)
    require(not absent, f"{label}: missing field {min(absent) if absent else ''}")
    require(not extra, f"{label}: unexpected field {brief(min(extra)) if extra else ''}")


def uint(value, label, maximum=U64, minimum=0):
    require(type(value) is int and minimum <= value <= maximum,
            f"{label}: expected an exact integer in [{minimum}, {maximum}], got {brief(value)}")
    return value


def optional_uint(value, label, maximum=U64, minimum=0):
    return None if value is None else uint(value, label, maximum, minimum)


def exact(value, expected, label):
    require(type(value) is type(expected) and value == expected,
            f"{label}: expected {expected!r}, got {brief(value)}")


def text(value, label, maximum=MAX_LINE, allow_empty=False):
    require(isinstance(value, str) and (allow_empty or value),
            f"{label}: expected {'text' if allow_empty else 'nonempty text'}")
    # Escaped lone surrogates pass JSON decoding but cannot be emitted by the producer.
    try:
        size = len(value.encode("utf-8"))
    except UnicodeEncodeError as error:
        raise ValueError(f"{label}: invalid Unicode scalar value (surrogates not allowed)") from error
    require(size <= maximum, f"{label}: exceeds {maximum} UTF-8 bytes")


def array(value, label, maximum, minimum=0):
    require(isinstance(value, list), f"{label}: expected an array")
    require(minimum <= len(value) <= maximum,
            f"{label}: expected {minimum} to {maximum} entries, got {len(value)}")
    return value


def ids(value, label, maximum):
    result = set()
    for item in array(value, label, maximum, 1):
        n = uint(item, label, U32)
        require(n not in result, f"{label}: duplicate ID {n}")
        result.add(n)
    return result


def object_without_duplicates(pairs):
    result = {}
    for name, value in pairs:
        require(name not in result, f"duplicate JSON object key {brief(name)}")
        result[name] = value
    return result


def reject_constant(value):
    raise ValueError(f"nonstandard JSON constant {value}")


def read_report(path):
    records = []
    total = 0
    with path.open("rb") as report:
        while line := report.readline(MAX_LINE + 1):
            number = len(records) + 1
            try:
                total += len(line)
                require(len(line) <= MAX_LINE, f"line exceeds {MAX_LINE} bytes")
                require(total <= MAX_REPORT, f"report exceeds {MAX_REPORT} bytes")
                require(number <= MAX_RECORDS, f"report exceeds {MAX_RECORDS} records")
                require(line.endswith(b"\n"), "missing final newline (incomplete JSONL line)")
                record = json.loads(line.decode("utf-8"), object_pairs_hook=object_without_duplicates,
                                    parse_constant=reject_constant)
                require(isinstance(record, dict), "expected a JSON object record")
                records.append(record)
            except UnicodeDecodeError as error:
                raise ValueError(f"record {number}: invalid UTF-8 at byte {error.start + 1}") from error
            except json.JSONDecodeError as error:
                raise ValueError(f"record {number}: invalid JSON at column {error.colno}: {error.msg}") from error
            except (ValueError, RecursionError) as error:
                raise ValueError(f"record {number}: {error}") from error
    return records


def validate_identity(session):
    identity = session["identity"]
    require(isinstance(identity, dict), "identity: expected an object")
    for name, value in identity.items():
        require(name in IDENTITY_FIELDS | {"GenICamXmlBytes", "GenICamXmlSha256"},
                f"identity: unexpected field {brief(name)}")
        # A supported string/enum feature can return an observed empty value.
        text(value, f"identity.{name}", MAX_IDENTITY, allow_empty=True)
    unavailable = set()
    for name in array(session["unavailable_identity_fields"], "unavailable_identity_fields", 5):
        require(isinstance(name, str) and name in IDENTITY_FIELDS | {"GenICamXml"},
                f"unavailable_identity_fields: unexpected identity {brief(name)}")
        require(name not in unavailable, f"unavailable_identity_fields: duplicate {name}")
        unavailable.add(name)
    for name in sorted(IDENTITY_FIELDS):
        require((name in identity) != (name in unavailable), f"identity: {name} must be present or unavailable")
    xml_bytes = identity.get("GenICamXmlBytes")
    digest = identity.get("GenICamXmlSha256")
    if "GenICamXml" in unavailable:
        require(xml_bytes is None and digest is None, "identity: unavailable GenICamXml has size or digest")
    else:
        require(xml_bytes is not None and re.fullmatch(r"[1-9][0-9]{0,19}", xml_bytes),
                "identity.GenICamXmlBytes: expected positive decimal size")
        uint(int(xml_bytes), "identity.GenICamXmlBytes")
        require(digest is None or re.fullmatch(r"[0-9a-f]{64}", digest),
                "identity.GenICamXmlSha256: expected lowercase SHA-256")


def validate_session(record):
    exact(record.get("record"), "session", "first record type")
    exact(record.get("schema"), SCHEMA, "schema")
    exact(record.get("schema_version"), 1, "schema_version")
    fields(record, (*FIELDS["session"], "record"), "session")
    exact(record["timestamp_qualified"], False, "timestamp_qualified")
    for name in SESSION_TEXT:
        text(record[name], name, MAX_IDENTITY if name in ("device_id", "profile_id") else MAX_LINE)
    exact(record["backend"], "aravis", "backend")
    require("\0" not in record["device_id"], "device_id: contains NUL")
    if record["provider_source_revision"] is not None:
        text(record["provider_source_revision"], "provider_source_revision", MAX_IDENTITY)
    validate_identity(record)
    interface = record["interface"]
    require(interface in PATHS, f"interface: unsupported value {brief(interface)}")
    device_type = record["native_device_type"]
    expected_interface = {"ArvGvDevice": "gige_vision", "ArvFakeDevice": "fake"}.get(device_type, "other")
    exact(interface, expected_interface, f"interface for native_device_type {brief(device_type)}")
    frequency = optional_uint(record["diagnostic_tick_frequency_hz"], "diagnostic_tick_frequency_hz")
    status = "not_available" if interface != "gige_vision" else "read_failed" if frequency is None else "observed"
    exact(record["diagnostic_tick_frequency_status"], status, "diagnostic_tick_frequency_status")
    require(interface == "gige_vision" or frequency is None,
            "diagnostic_tick_frequency_hz: only GigE Vision has a diagnostic frequency read")
    for name, limit in LIMITS.items():
        exact(record[name], limit, name)
    selected = ids(record["selected_transports"], "selected_transports", MAX_TRANSPORTS)
    requested = uint(record["requested_payloads_per_transport"], "requested_payloads_per_transport", MAX_PAYLOADS, 1)
    uint(record["receive_deadline_ms"], "receive_deadline_ms", MAX_DEADLINE_MS, 1)
    uint(record["configuration_generation"], "configuration_generation", minimum=1)
    return selected, requested


def validate_image(record):
    config, rep = record["configuration"], record["representation"]
    fields(config, CONFIG_FIELDS, "configuration")
    for name in CONFIG_FIELDS[:-1]:
        uint(config[name], f"configuration.{name}", U32, int(name in ("width", "height")))
    # The evidence field is a signed chrono::nanoseconds count.
    exposure = config["exposure_ns"]
    require(type(exposure) is int and -2**63 <= exposure < 2**63,
            f"configuration.exposure_ns: expected exact signed 64-bit integer, got {brief(exposure)}")
    fields(rep, REP_FIELDS, "representation")
    for name in REP_FIELDS:
        check = optional_uint if name == "significant_bits" else uint
        check(rep[name], f"representation.{name}", U32)
    expected = REPRESENTATIONS.get(rep["pfnc"])
    require(expected == tuple(rep[name] for name in REP_FIELDS[1:]),
            f"representation: descriptor does not match PFNC {rep['pfnc']:#x}")
    return config["width"] * rep["storage_bits"] // 8


def minimum_span(record, row_bytes, stride):
    require(stride >= row_bytes, f"source stride: expected at least {row_bytes}, got {stride}")
    span = (record["configuration"]["height"] - 1) * stride + row_bytes
    require(span <= U64, "source span exceeds unsigned 64-bit range")
    return span


def parent_key(record):
    return (uint(record["transport_id"], "transport_id", U32),
            uint(record["receiver_generation"], "receiver_generation", minimum=1),
            uint(record["payload_occurrence"], "payload_occurrence", MAX_PAYLOADS, 1))


@dataclass
class Receiver:
    products: set
    last: tuple = None
    category: str = None
    channel: int = None
    payloads: int = 0
    components: int = 0
    missing_buffer: int = 0
    missing_system: int = 0


@dataclass
class Payload:
    record: dict
    components: list
    native_ids: set


@dataclass
class ValidatedReport:
    session: dict
    payloads: dict


def validate_declaration(record, receiver, product):
    require(len(receiver.products) < MAX_PRODUCTS, f"too many declared products (max {MAX_PRODUCTS})")
    row_bytes = validate_image(record)
    stride = optional_uint(record["declared_source_stride"], "declared_source_stride", minimum=1)
    span = optional_uint(record["declared_source_span"], "declared_source_span", minimum=1)
    required = minimum_span(record, row_bytes, row_bytes if stride is None else stride)
    require(span is None or span >= required, f"declared_source_span: expected at least {required}, got {span}")
    receiver.products.add(product)
    return row_bytes


def require_siblings(payload, parent, expected):
    actual = set(payload.components)
    require(actual == expected, f"payload {parent}: expected {len(expected)} components, got {len(actual)}; "
                                f"missing sibling products {sorted(expected - actual)}")


def validate_payload(record, parent, receiver, payloads, session, requested, generations, channels):
    transport, generation, occurrence = parent
    require(parent not in payloads, f"duplicate payload key {parent}")
    require(receiver.payloads < requested, f"transport {transport}: expected {requested} payloads, "
                                           f"got at least {receiver.payloads + 1}")
    if receiver.last is not None:
        require_siblings(payloads[receiver.last], receiver.last, receiver.products)
        exact(generation, receiver.last[1], "receiver_generation (no restart within one selected session)")
    require(generation not in generations or generations[generation] == transport,
            f"receiver_generation {generation} already used by transport {generations.get(generation)}")
    exact(occurrence, receiver.payloads + 1, "payload_occurrence (contiguous from one)")
    category = record["payload_category"]
    require(category in ("multipart", "image"), f"payload_category: unsupported {brief(category)}")
    require(category != "image" or len(receiver.products) == 1, "image payload requires exactly one declared product")
    channel = optional_uint(record["native_channel"], "native_channel", MAX_GVSP_CHANNEL)
    if channel is None:
        require(session["selected_transports"] == [0] and receiver.products == {0} and category == "image",
                "null native_channel requires the legacy singleton transport/product zero and an image payload")
    else:
        require(session["interface"] == "gige_vision", "a verified native_channel requires GigE Vision")
    require(channel is None or channel not in channels or channels[channel] == transport,
            f"native_channel {channel} already used by transport {channels.get(channel)}")
    if receiver.last is not None:
        exact(category, receiver.category, "payload_category within receiver")
        exact(channel, receiver.channel, "native_channel within receiver")
    products = ids(record["product_ids"], "product_ids", MAX_PRODUCTS)
    require(products == receiver.products, f"product_ids: expected {sorted(receiver.products)}, got {sorted(products)}")
    exact(record["raw_device_ticks"], None, "raw_device_ticks")
    exact(record["actual_stream_timestamp_path"], PATHS[session["interface"]], "actual_stream_timestamp_path")
    uint(record["native_block_id"], "native_block_id")
    buffer, system = (optional_uint(record[name], name) for name in STAMP_FIELDS)
    receiver.missing_buffer += buffer is None
    receiver.missing_system += system is None
    receiver.payloads += 1
    receiver.last, receiver.category, receiver.channel = parent, category, channel
    generations[generation] = transport
    if channel is not None:
        channels[channel] = transport
    payloads[parent] = Payload(record, [], set())


def validate_component(record, parent, payload, receiver, product, declaration, row_bytes, session, mappings):
    require(product not in payload.components, "duplicate component for product")
    require(receiver.last == parent, f"component must follow its receiver's current payload {receiver.last}")
    exact(record["configuration_generation"], session["configuration_generation"], "configuration_generation")
    exact(record["descriptor_timestamp_valid"], False, "descriptor_timestamp_valid")
    exact(record["timestamp_provenance"], PROVENANCE, "timestamp_provenance")
    validate_image(record)
    for name in ("configuration", "representation"):
        for field, value in declaration[name].items():
            exact(record[name][field], value, f"{name}.{field} vs declared product")
    stride = uint(record["source_row_stride"], "source_row_stride", minimum=1)
    span = minimum_span(record, row_bytes, stride)
    declared_stride, declared_span = declaration["declared_source_stride"], declaration["declared_source_span"]
    if declared_stride is not None:
        exact(stride, declared_stride, "source_row_stride vs declared product")
    require(declared_span is None or declared_span >= span,
            f"declared_source_span: observed stride requires {span}, got {declared_span}")
    native_id = uint(record["native_component_id"], "native_component_id", U32)
    if receiver.category == "multipart":
        exact(record["native_component_namespace"], "gvsp_data_purpose_id", "native_component_namespace")
        require(native_id != 0, "native_component_id: expected nonzero GVSP Data Purpose ID")
        require(declared_stride is not None and declared_span == span,
                "multipart requires declared stride and exact minimum source span")
    else:
        exact(record["native_component_namespace"], "plain_image_field", "native_component_namespace")
        exact(native_id, 0, "native_component_id for a plain image")
    if product in mappings:
        exact(native_id, mappings[product], "native_component_id vs earlier observation of product")
    require(native_id not in payload.native_ids, f"native_component_id {native_id} already used in payload")
    mappings[product] = native_id
    payload.native_ids.add(native_id)
    payload.components.append(product)
    receiver.components += 1


def reconcile_entries(entries, group, key, expected, maximum, extra_fields=()):
    seen = set()
    count_names = tuple(next(iter(expected.values())))
    for entry in array(entries, f"summary.{group}", maximum):
        fields(entry, (key, *count_names, *extra_fields), f"summary.{group} entry")
        identity = uint(entry[key], f"summary.{group}.{key}", U32)
        label = f"summary.{group} {key}={identity}"
        require(identity in expected, f"{label}: unexpected ID")
        require(identity not in seen, f"{label}: duplicate ID")
        seen.add(identity)
        for name, actual in expected[identity].items():
            exact(entry[name], actual, f"{label}.{name} vs observations")
        for name in extra_fields:
            uint(entry[name], f"{label}.{name} (receiver statistic)")
    require(seen == expected.keys(), f"summary.{group}: missing {key} entries {sorted(expected.keys() - seen)}")


def reconcile_summary(record, receivers, declarations, product_counts, requested):
    expect = {"cleanup_outcome": "succeeded", "deadline_outcome": "completed"}
    for name, value in expect.items():
        exact(record[name], value, f"summary.{name}")
    missing_payloads = missing_components = 0
    for transport, receiver in receivers.items():
        missing_payloads += requested - receiver.payloads
        expected_components = requested * len(receiver.products)
        missing_components += expected_components - receiver.components
        exact(receiver.payloads, requested, f"transport {transport} payload count")
        exact(receiver.components, expected_components, f"transport {transport} logical image count")
    for product in declarations:
        exact(product_counts[product], requested, f"product {product} logical image count")

    # The selected observer alone consumes freshly started wrappers. Each
    # successful receive increments delivered_frames once per logical lease;
    # a late successful receive cannot end in a completed report. The other
    # counters describe receive attempts/pool behavior, not observations.
    transport_counts = {t: dict(payloads=r.payloads, missing_sdk_buffer_timestamp=r.missing_buffer,
                                missing_sdk_system_timestamp=r.missing_system, delivered_frames=r.components)
                        for t, r in receivers.items()}
    reconcile_entries(record["transports"], "transports", "transport_id", transport_counts,
                      MAX_TRANSPORTS, INDEPENDENT_STATISTICS)
    reconcile_entries(record["products"], "products", "product_id", {p: dict(images=product_counts[p]) for p in declarations},
                      MAX_TRANSPORTS * MAX_PRODUCTS)
    exact(record["missing_payloads"], missing_payloads, "summary.missing_payloads")
    exact(record["missing_logical_images"], missing_components, "summary.missing_logical_images")


def validate_report(records):
    require(records, "missing session and final summary")
    session = records[0]
    try:
        selected, requested = validate_session(session)
    except ValueError as error:
        raise ValueError(f"record 1 (session): {error}") from error
    receivers = {t: Receiver(set()) for t in session["selected_transports"]}
    declarations, payloads, mappings, generations, channels = {}, {}, {}, {}, {}
    product_counts = Counter()
    topology_closed = False
    for number, record in enumerate(records[1:], 2):
        kind = record.get("record")
        context = f"record {number} ({brief(kind)})"
        try:
            require(isinstance(kind, str) and kind in FIELDS, f"unsupported record type {brief(kind)}")
            require(kind != "session", "duplicate session; session must appear first")
            require(kind != "summary" or number == len(records), "summary must appear exactly once and last")
            fields(record, (*FIELDS[kind], "record"), kind)
            if kind != "product":
                exact(record["timestamp_qualified"], False, "timestamp_qualified")
            if kind == "product":
                require(not topology_closed, "product declarations must precede observations")
                transport = uint(record["transport_id"], "transport_id", U32)
                product = uint(record["product_id"], "product_id", U32)
                context += f" transport {transport}, product {product}"
                require(transport in selected, "product refers to an unselected transport")
                require(product not in declarations, "duplicate product declaration")
                row_bytes = validate_declaration(record, receivers[transport], product)
                declarations[product] = record, row_bytes
                continue
            if not topology_closed:
                for t, receiver in receivers.items():
                    require(receiver.products, f"selected transport {t} has no declared product")
                topology_closed = True
            if kind == "summary":
                # Reconcile session payload counts even if the remaining siblings
                # are complete (the original independent review finding).
                for receiver in receivers.values():
                    if receiver.last is not None:
                        require_siblings(payloads[receiver.last], receiver.last, receiver.products)
                reconcile_summary(record, receivers, declarations, product_counts, requested)
                return ValidatedReport(session, payloads)
            parent = parent_key(record)
            context += f" payload {parent}"
            transport = parent[0]
            require(transport in selected, f"unselected transport {transport}")
            receiver = receivers[transport]
            if kind == "payload":
                validate_payload(record, parent, receiver, payloads, session, requested, generations, channels)
            else:
                product = uint(record["product_id"], "product_id", U32)
                context += f", product {product}"
                require(parent in payloads, "parent payload must exist before component")
                require(product in declarations, "unknown component product")
                require(product in receiver.products, f"product belongs to transport {declarations[product][0]['transport_id']}")
                # Transport, payload and unique-sibling bounds jointly cap
                # component observations at MAX_COMPONENTS.
                declaration, row_bytes = declarations[product]
                validate_component(record, parent, payloads[parent], receiver, product, declaration, row_bytes, session, mappings)
                product_counts[product] += 1
        except ValueError as error:
            raise ValueError(f"{context}: {error}") from error
    raise ValueError("missing final summary record")