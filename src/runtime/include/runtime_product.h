#pragma once

#include <string_view>

namespace RuntimeProduct {

struct Descriptor {
    std::string_view displayName;
};

// The executable links exactly one small provider definition
// (src/product/base_product.cpp), so the runtime library stays product-neutral.
const Descriptor& Active() noexcept;

} // namespace RuntimeProduct
