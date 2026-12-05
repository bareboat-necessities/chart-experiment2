#pragma once

#include <functional>

class GDALDataset;
class OGRLineString;

namespace chart {

// Apply the shared-edge selection from S-101 DEPARE03 to an S-57 cell.
// Open the dataset with RETURN_LINKAGES and RETURN_PRIMITIVES enabled.
// Selected explicit depth contours are handled by the ordinary curve pass.
void for_each_safety_boundary(GDALDataset& dataset, double safety_contour,
                              const std::function<void(const OGRLineString&, bool dashed)>& emit);

} // namespace chart
