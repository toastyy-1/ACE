// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "types.hpp"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

// opens a CSV on construction, and closes the file on destruction
// to write a row: check due(), add() every column, then end_row()
class DataExport {
    public:

    // opens the file
    // interval is the sim seconds between written rows (0 = write every step)
    // columns are the names to write, a vector's name stands for all its components (empty = write every column)
    DataExport(const std::string& filename, double interval, const std::vector<std::string>& columns);

    // on death, flushes and closes the file
    ~DataExport();

    // can't be copied (two objects would close the same file)
    DataExport(const DataExport&) = delete;
    DataExport& operator=(const DataExport&) = delete;

    // true if a row should be written at this time, call it once every time step
    bool due(double t);

    // adds a column to the current row, vectors get one column per component (name + "x", ...)
    // every row has to add the same columns in the same order
    void add(std::string_view name, double value) { add_component(name, "", value); }
    void add(std::string_view name, const Vec3& v);
    void add(std::string_view name, const Quat& q);
    void add(std::string_view name, const double* values, int n); // name0, name1, ...

    // finishes the row, and writes the header before the first one
    void end_row();

    private:

    static constexpr size_t MAX_VALUE_SIZE = 32; // longest number to_chars writes, and its comma

    // a column with its last value, whose text is reused as long as the value stays the same
    struct Column {
        bool keep = false; // false if it isn't written
        uint64_t bits = 0; // the value's bits, so 0 and -0 differ
        size_t size = 0;   // of the text, 0 before the first value
        char text[MAX_VALUE_SIZE];
    };

    void add_component(std::string_view name, std::string_view component, double value);
    void add_to_header(std::string_view name, std::string_view component);
    void write_header();
    void flush();

    FILE* file = nullptr;
    std::string filename;

    std::vector<std::string> names; // columns asked for
    std::vector<bool> found;        // which of those exist
    std::vector<Column> columns;    // every added column
    size_t col = 0;                 // column of the current row
    std::string header;             // column names, collected during the first row
    bool header_written = false;

    std::vector<char> buffer; // rows that aren't in the file yet
    size_t used = 0;          // bytes of it in use
    std::chrono::steady_clock::time_point last_flush;

    double interval = 0.0; // sim seconds between rows
    double next_t = 0.0;   // sim time the next row is due
};
