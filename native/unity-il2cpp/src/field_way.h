// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <vector>

namespace uht::unity {

// Where a value is, some fields on from an object.
struct FieldWay {
    // Each is the place of a field that holds the next object.
    std::vector<std::size_t> through;
    std::size_t offset = 0;

    // Into a field of the object the way leads to: the first one, or the one the last field holds.
    void IntoObject(std::size_t field) {
        if (begun_) through.push_back(offset);
        begun_ = true;
        offset = field;
    }
    // Into a field of the struct the last field is, whose place counts the object header a boxed one carries.
    void IntoStruct(std::size_t field, std::size_t header) { offset += field - header; }

private:
    bool begun_ = false;
};

}  // namespace uht::unity
