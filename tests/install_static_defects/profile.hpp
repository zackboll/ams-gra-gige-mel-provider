#pragma once

#include <gige_mel/backend.hpp>

std::shared_ptr<gige_mel::backend::ICameraBackend> make_fixture_backend(bool supply_defects);