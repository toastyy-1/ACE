// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#include "sim/inc/data_export.hpp"
#include <bit>
#include <charconv>
#include <cstring>
#include <iostream>

static constexpr size_t FLUSH_SIZE = 1 << 18;                       // bytes
static constexpr auto   FLUSH_TIME = std::chrono::milliseconds(100); // real time, keeps the file fresh for live plots

/**
 * @brief opens the file
 * @param filename name of the file to export
 * @param interval how often (in seconds of sim time) a new line is expected to export
 * @param columns names of the columns to write, empty for all of them
 */
DataExport::DataExport(const std::string& filename, double interval, const std::vector<std::string>& columns)
    : filename(filename), names(columns), found(columns.size()), interval(interval) {
    file = std::fopen(filename.c_str(), "wb");
    if (!file) {
        std::perror(filename.c_str());
        return;
    }
    std::setvbuf(file, nullptr, _IONBF, 0); // the rows are already buffered here
    buffer.resize(FLUSH_SIZE + (1 << 14));
}

/**
 * @brief destructor for data export
 */
DataExport::~DataExport() {
    if (!file) return;
    flush();
    std::fclose(file);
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
 * @brief adds one value to the current row, if its column is wanted
 * @param name column name
 * @param component added to the name for one part of a vector, else empty
 * @param value
 */
void DataExport::add_component(std::string_view name, std::string_view component, double value) {
    if (!header_written) add_to_header(name, component);
    Column& c = columns[col++];
    if (!c.keep) return;

    uint64_t bits = std::bit_cast<uint64_t>(value);
    if (bits != c.bits || c.size == 0) {
        char* end = std::to_chars(c.text, c.text + MAX_VALUE_SIZE - 1, value).ptr;
        *end++ = ',';
        c.bits = bits;
        c.size = end - c.text;
    }

    if (buffer.size() - used < MAX_VALUE_SIZE) buffer.resize(2 * buffer.size());
    std::memcpy(buffer.data() + used, c.text, MAX_VALUE_SIZE); // a fixed size is faster
    used += c.size;
}

/**
 * @brief decides if a column is wanted, and adds it to the header if so
 * @param name column name
 * @param component added to the name for one part of a vector, else empty
 */
void DataExport::add_to_header(std::string_view name, std::string_view component) {
    std::string full = std::string(name) + std::string(component);

    // a vector is asked for without the underscore before its components
    std::string_view group = name;
    if (!component.empty() && group.ends_with('_')) group.remove_suffix(1);

    bool wanted = names.empty();
    for (size_t i = 0; i < names.size(); i++) {
        if (names[i] == full || names[i] == group) wanted = found[i] = true;
    }
    columns.push_back({.keep = wanted});
    if (wanted) header += full + ',';
}

/**
 * @brief adds a column for each component of a vector
 * @param name column name, before the x/y/z
 * @param v
 */
void DataExport::add(std::string_view name, const Vec3& v) {
    add_component(name, "x", v.x);
    add_component(name, "y", v.y);
    add_component(name, "z", v.z);
}

/**
 * @brief adds a column for each component of a quaternion
 * @param name column name, before the w/x/y/z
 * @param q
 */
void DataExport::add(std::string_view name, const Quat& q) {
    add_component(name, "w", q.w);
    add_component(name, "x", q.x);
    add_component(name, "y", q.y);
    add_component(name, "z", q.z);
}

/**
 * @brief adds a column for each value of a list
 * @param name column name, before the index
 * @param values
 * @param n number of values
 */
void DataExport::add(std::string_view name, const double* values, int n) {
    for (int i = 0; i < n; i++) {
        char index[12];
        char* end = std::to_chars(index, index + sizeof(index), i).ptr;
        add_component(name, std::string_view(index, end - index), values[i]);
    }
}

/**
 * @brief finishes the row built by add(), and writes the buffered rows once there are enough or they get old
 */
void DataExport::end_row() {
    if (!header_written) write_header();
    col = 0;
    if (header.empty()) return; // no column is wanted
    buffer[used - 1] = '\n';
    if (used >= FLUSH_SIZE || std::chrono::steady_clock::now() - last_flush >= FLUSH_TIME) flush();
}

/**
 * @brief writes the header, and warns about columns that don't exist
 */
void DataExport::write_header() {
    header_written = true;
    for (size_t i = 0; i < names.size(); i++) {
        if (!found[i]) std::cerr << "config error: " << filename << " has no column '" << names[i] << "', ignoring\n";
    }
    if (header.empty()) return;
    header.back() = '\n';
    std::fwrite(header.data(), 1, header.size(), file);
}

/**
 * @brief writes the buffered rows to the file
 */
void DataExport::flush() {
    if (used) std::fwrite(buffer.data(), 1, used, file);
    used = 0;
    last_flush = std::chrono::steady_clock::now();
}
