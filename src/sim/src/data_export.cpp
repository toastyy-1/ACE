// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#include "sim/inc/data_export.hpp"
#include <charconv>

static constexpr size_t FILE_BUFFER_SIZE = 1 << 20;

/**
 * @brief
 * @param filename name of the file to export
 * @param interval how often (in seconds of sim time) a new line is expected to export
 */
DataExport::DataExport(const std::string& filename, double interval) : interval(interval) {
    file = std::fopen(filename.c_str(), "wb");
    if (!file) {
        std::perror(filename.c_str());
        return;
    }
    std::setvbuf(file, nullptr, _IOFBF, FILE_BUFFER_SIZE);
}

/**
 * @brief destructor for data export
 */
DataExport::~DataExport() {
    if (file) std::fclose(file);
}

/**
 * @brief checks if a row should be written, and schedules the next one if so
 * @param t sim time (s)
 * @return true if a row is due
 */
bool DataExport::due(double t) {
    // small tolerance since t accumulates float error each step
    if (!file || t < next_t - 1e-9) return false;
    next_t += interval;
    if (next_t < t) next_t = t + interval; // jumped past several intervals (or first row), don't try to catch up
    return true;
}

/**
 * @brief adds a column to the current row
 * @param name column name in the header
 * @param value
 */
void DataExport::add(const std::string& name, double value) {
    if (!header_written) header += name + ',';

    char buf[32];
    row.append(buf, std::to_chars(buf, buf + sizeof(buf), value).ptr);
    row += ',';
}

/**
 * @brief adds a column for each component of a vector
 * @param name column name, before the x/y/z
 * @param v
 */
void DataExport::add(const std::string& name, const Vec3& v) {
    add(name + 'x', v.x);
    add(name + 'y', v.y);
    add(name + 'z', v.z);
}

/**
 * @brief adds a column for each component of a quaternion
 * @param name column name, before the w/x/y/z
 * @param q
 */
void DataExport::add(const std::string& name, const Quat& q) {
    add(name + 'w', q.w);
    add(name + 'x', q.x);
    add(name + 'y', q.y);
    add(name + 'z', q.z);
}

/**
 * @brief writes the row built by add() to the file
 */
void DataExport::end_row() {
    if (!header_written) {
        header.back() = '\n';
        std::fwrite(header.data(), 1, header.size(), file);
        header_written = true;
    }
    row.back() = '\n';
    std::fwrite(row.data(), 1, row.size(), file);
    row.clear();
}
