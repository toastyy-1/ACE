// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "types.hpp"
#include <cstdio>
#include <string>

// opens a CSV on construction, and closes the file on destruction
// to write a row: check due(), add() every column, then end_row()
class DataExport {
    public:

    // opens the file
    // interval is the sim seconds between written rows (0 = write every step)
    DataExport(const std::string& filename, double interval);

    // on death, flushes and closes the file
    ~DataExport();

    // can't be copied (two objects would close the same file)
    DataExport(const DataExport&) = delete;
    DataExport& operator=(const DataExport&) = delete;

    // true if a row should be written at this time, call it once every time step
    bool due(double t);

    // adds a column to the current row, vectors get one column per component (name + "x", ...)
    // every row has to add the same columns in the same order
    void add(const std::string& name, double value);
    void add(const std::string& name, const Vec3& v);
    void add(const std::string& name, const Quat& q);

    // writes the finished row, and the header before the first one
    void end_row();

    private:

    // the file the data is writing to (rows are buffered in memory and written in large chunks)
    FILE* file = nullptr;

    std::string header; // column names, collected during the first row
    bool header_written = false;
    std::string row;    // the row being built

    double interval = 0.0; // sim seconds between rows
    double next_t = 0.0;   // sim time the next row is due
};
