"""Deterministic selected v1 records, including the producer's full field layout."""

import json


UINT64_MAX = 2**64 - 1
QUALIFICATION_REASON = (
    "observation only: no camera timing profile establishes the timestamp event (integration start), "
    "epoch, clock domain or continuity; the adapter's FrameDescriptor timestamp remains invalid"
)


def encode(records):
    return "".join(json.dumps(record, separators=(",", ":")) + "\n" for record in records).encode()


def complete_report(singleton=False, reverse=False):
    topology = {0: [0]} if singleton else {0: [100, 300], 1: [200]}
    transports = list(topology)[::(-1 if reverse else 1)]
    gvsp = not singleton
    records = [dict(
        record="session", schema="gige-mel.aravis-selected-timing", schema_version=1,
        provider_version="0.1.0", backend="aravis", device_id="Fixture", profile_id="FixtureProfile",
        compiled_sdk_version="0.8.36", runtime_sdk_version="0.8.36",
        interface="gige_vision" if gvsp else "fake",
        native_device_type="ArvGvDevice" if gvsp else "ArvFakeDevice",
        identity=dict(DeviceVendorName="Fixture", DeviceModelName="Virtual", DeviceVersion="1",
                      GenICamXmlBytes="1234", GenICamXmlSha256="ab" * 32),
        unavailable_identity_fields=["DeviceFirmwareVersion"], provider_source_revision="fixture-source",
        diagnostic_tick_frequency_hz=0 if gvsp else None,
        diagnostic_tick_frequency_status="observed" if gvsp else "not_available",
        diagnostic_tick_frequency_read=(
            "separate read by this diagnostic through arv_gv_device_get_timestamp_tick_frequency() (GVBS "
            "0x093C/0x0940) before stream creation; NOT the value the SDK stream sampled during its own "
            "construction, which may differ or fail; not proof of the stream's timestamp path" if gvsp else
            "not read: the in-process Fake device is not an ArvGvDevice"),
        sdk_buffer_timestamp_source=(
            "conditional on the tick frequency the SDK stream read during its own construction (see "
            "sdk_stream_timestamp_paths); which branch this stream took is unverified" if gvsp else
            "pinned SDK Fake fill: g_get_real_time() * 1000 (src/arvfakecamera.c:786)"),
        sdk_system_timestamp_source=(
            "host g_get_real_time() * 1000 when the SDK processes the GVSP leader (src/arvgvstream.c:458)" if gvsp else
            "same value as the buffer timestamp (src/arvfakecamera.c:787)"),
        selected_transports=transports, configuration_generation=47, requested_payloads_per_transport=3,
        receive_deadline_ms=2000, max_transports=8, max_payloads_per_transport=32, max_components_per_payload=4,
        max_components=1024, max_line_bytes=4096, max_report_bytes=2097152, max_identity_bytes=256,
        timestamp_qualified=False, qualification_reason=QUALIFICATION_REASON,
    )]
    products = {}
    for t in transports:
        for p in topology[t]:
            width, height, bits = (5, 3, 16) if p == 300 else (13, 7, 8 if singleton else 32)
            stride = width * bits // 8 + (4 if t == 0 and gvsp else 0)
            declaration = dict(
                record="product", transport_id=t, product_id=p,
                configuration=dict(width=width, height=height, offset_x=0, offset_y=0,
                                   frame_rate_hz=50, exposure_ns=1000000),
                representation=dict(pfnc={8: 0x01080001, 16: 0x01100007, 32: 0x0120012f}[bits],
                                    storage_bits=bits, significant_bits=None if bits == 32 else bits,
                                    components_per_pixel=1, encoding=3 if bits == 32 else 1,
                                    byte_order=1 if bits == 8 else 2, alignment=0, layout=0),
                declared_source_stride=stride if gvsp else None,
                declared_source_span=(height - 1) * stride + width * bits // 8 if gvsp else None,
            )
            products[p] = declaration, stride
            records.append(declaration)
    for i in range(3):
        groups = []
        for index, t in enumerate(transports):
            multipart = len(topology[t]) > 1
            parent = dict(transport_id=t, receiver_generation=14 + index, payload_occurrence=i + 1)
            buffer = (UINT64_MAX, UINT64_MAX, 0)[i] if t == 0 else (None, 0, 7)[i]
            system = (0, 4, 8)[i] if t == 0 else (9, None, 1)[i]
            payload = dict(
                record="payload", **parent, native_block_id=((65535, 65535, 1) if t == 0 else (65535, 1, 2))[i],
                native_channel=t if gvsp else None, payload_category="multipart" if multipart else "image",
                sdk_buffer_timestamp_ns=buffer, sdk_system_timestamp_ns=system if gvsp else buffer,
                raw_device_ticks=None, actual_stream_timestamp_path=("unverified" if gvsp else
                                                                     "pinned_fake_fill_host_wall_clock"),
                product_ids=list(topology[t]), timestamp_qualified=False,
            )
            group = [payload]
            for p in topology[t]:
                declaration, stride = products[p]
                group.append(dict(
                    record="component", **parent, product_id=p,
                    native_component_id={100: 17, 300: 29}[p] if multipart else 0,
                    native_component_namespace="gvsp_data_purpose_id" if multipart else "plain_image_field",
                    configuration_generation=47, configuration=dict(declaration["configuration"]),
                    source_row_stride=stride, representation=dict(declaration["representation"]),
                    timestamp_provenance="parent SDK payload only; no component timing established",
                    descriptor_timestamp_valid=False, timestamp_qualified=False,
                ))
            groups.append(group)
        for slot in range(max(map(len, groups))):  # round-robin receivers; siblings may interleave
            records.extend(g[slot] for g in groups if slot < len(g))
    records.append(dict(
        record="summary", transports=[dict(transport_id=t, payloads=3, missing_sdk_buffer_timestamp=int(t == 1),
                                           missing_sdk_system_timestamp=int(t == 1), delivered_frames=3 * len(topology[t]),
                                           incomplete_frames=0, timeout_count=1, pool_starvation_events=0) for t in transports],
        products=[dict(product_id=p, images=3) for p in products], missing_payloads=0, missing_logical_images=0,
        deadline_outcome="completed", cleanup_outcome="succeeded", timestamp_qualified=False,
    ))
    return records


def without_final_transport_zero_payload(records):
    """Original review finding: no orphan/gap, but request and summary still say 3."""
    return [r for r in records if not (r.get("transport_id") == 0 and r.get("payload_occurrence") == 3)]