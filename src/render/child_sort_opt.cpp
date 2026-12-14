#include <Geode/Geode.hpp>
#include <Geode/modify/CCNode.hpp>

#include <algorithm>
#include <cstdint>
#include <vector>

using namespace geode::prelude;

namespace {

struct ChildOrderEntry {
    uint64_t sortKey;
    CCObject* child;

    bool operator<(const ChildOrderEntry& other) const noexcept {
        return sortKey < other.sortKey;
    }
};

thread_local std::vector<ChildOrderEntry> g_childOrders;

inline uint64_t makeSortKey(int zOrder, uint32_t arrival) noexcept {
    const uint64_t z = static_cast<uint64_t>(static_cast<uint32_t>(zOrder) ^ 0x80000000u);
    return (z << 32) | static_cast<uint64_t>(arrival);
}

}

class $modify(SkkFastChildSort, CCNode) {
    void sortAllChildrenNoIndex() {
        constexpr unsigned kMinFastSortChildren = 512;
        if (!m_pChildren || !m_pChildren->data || m_pChildren->data->num < kMinFastSortChildren) {
            CCNode::sortAllChildrenNoIndex();
            return;
        }

        auto* children = m_pChildren->data;
        const unsigned count = children->num;
        auto& orders = g_childOrders;
        orders.resize(count);
        ChildOrderEntry* dst = orders.data();
        CCObject** arr = children->arr;

        for (unsigned i = 0; i < count; ++i) {
            CCObject* obj = arr[i];
            dst[i] = {
                makeSortKey(obj->m_nZOrder, static_cast<uint32_t>(obj->m_uOrderOfArrival)),
                obj
            };
        }

        if (!std::is_sorted(dst, dst + count)) {
            std::sort(dst, dst + count);
            for (unsigned i = 0; i < count; ++i) {
                arr[i] = dst[i].child;
            }
        }
    }
};
