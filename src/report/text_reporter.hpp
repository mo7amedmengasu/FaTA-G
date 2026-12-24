#pragma once
#include "report_data.hpp"
#include <iosfwd>
namespace fatag {
class TextReporter { public: static void write(std::ostream&, const ReportData&); };
} // namespace fatag
