# Camera Profile Examples

Start with the [installed profile example](../examples/installed_camera_profile/README.md)
for an independent build using the installed SPI. The other examples serve as
internal development references. Read the [minimal profile walkthrough](camera-profile-tutorial.md)
for the code and the [C++ Interface](index.md#camera-profile-c-interface)
for the types. In the generated reference, each C++ file page links to its
line-numbered source. The CMake links go to the exact source revision on GitHub.

| Reference implementation | Profile source | Module entry point and descriptor | Standalone build |
| --- | --- | --- | --- |
| Installed demonstration (canonical minimal profile, software fixture only) | [Demo policy and state](../examples/installed_camera_profile/profile.cpp) | Same file, with [export map](../examples/installed_camera_profile/exports.map) | [Installed SDK CMakeLists.txt](../examples/installed_camera_profile/CMakeLists.txt) and [deployment file](../examples/installed_camera_profile/deployment.json) |
| Cognex CIC-5000R (real-camera policy, fixture-qualified; inherits [monochrome defaults](../include/gige_mel/profile/mono_free_running_profile.hpp)) | [Cognex profile implementation](../camera_profiles/cognex_cic_5000r/profile.cpp), [Cognex profile declaration](../camera_profiles/cognex_cic_5000r/profile.hpp) | [Cognex module entry point](../camera_profiles/cognex_cic_5000r/module.cpp) | [Cognex CMakeLists.txt](../camera_profiles/cognex_cic_5000r/CMakeLists.txt) |
| Rate-limited (teaching and contract-test policy; uses composition) | [Rate-limited profile implementation](../examples/profile_module/rate_limited_policy.hpp) | [Rate-limited module descriptor](../examples/profile_module/module.cpp) | [Rate-limited CMakeLists.txt](../examples/profile_module/CMakeLists.txt) |
| Navigation record (optional navigation handler, fictional test record) | [Navigation record profile implementation](../examples/profile_module/navigation_record_policy.hpp) | [Navigation record module descriptor](../examples/profile_module/navigation_module.cpp) | Same project as rate-limited |
| Virtual optics (optional Image FOV; inherits monochrome defaults) | [Virtual optics profile and module](../examples/profile_module/virtual_optics_module.cpp) | Same file, unchanged v1 discovery | Same project as rate-limited |

Start with the [profile and state interfaces](../include/gige_mel/profile/camera_profile.hpp),
[typed feature service](../include/gige_mel/profile/device_features.hpp),
[frame facts and decisions](../include/gige_mel/profile/frame_policy.hpp), and
[matched-C++ module descriptor](../include/gige_mel/profile/profile_module.hpp).
See [profile loader](../src/selection/profile_loader.hpp) for the host side.

## Inherited virtual optics

`test_virtual_optics_v1` explicitly constructs a `MonoFreeRunningProfileState`
subclass from `open()`, reusing configuration, readback and preflight. The
unchanged factory passes explicit **virtual** deployment constants: sensor
384×256, focal lengths `(140, 95)` pixels and principal point `(192, 128)` in
pixel-edge coordinates. Edges start at `(0,0)` at the top left, increasing right
and down. A nonempty ROI must fit completely inside those sensor bounds. Each
angular extent is the difference of `atan2(edge - principal_point, focal_length)`
at the upper and lower ROI edges on that axis. An 80×60 ROI near the corner
and the same size ROI centered on the principal point produce different values
on both axes. This model is not an assumption about other profiles or lenses.

Build [the source-tree teaching project](../examples/profile_module/README.md)
with the host's matched C++ and build settings. It produces the legacy
`libvirtual_optics_profile.so` and the product-aware `libvirtual_product_optics_profile.so`.
The latter selects an immutable fictional lens for each of products 100, 200
and 300. Product 400 explicitly permits pitch fallback; unknown products and
missing required models return errors. With module contract fixtures enabled,
the build also combines these companions with fictional navigation. The modules
have no SDK or provider dependency. SDK-free tests use the ordinary module loader;
controlled Aravis and Pleora fixtures use the same fictional model with a test
clock. See the [callback evidence](tasks/GIGE-MEL-FOV-002-validation.md).