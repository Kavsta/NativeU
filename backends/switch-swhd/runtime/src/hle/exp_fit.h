// Derived first-fit index for heavily fragmented expanded heaps. Never serialized.
// The free map remains authoritative. An AVL node summarizes usable length after
// aligning each range's start. That same capacity is valid for tail allocation:
// floor_align(end - size) >= start iff ceil_align(start) + size <= end.
#pragma once
#include <algorithm>
#include <cstdint>
#include <memory>
#include <map>

class ExpFit {
    static constexpr unsigned levels = 11; // 4 through 4096
    struct Node;
    using Link = std::unique_ptr<Node>;
    struct Node {
        uint32_t base, length;
        int height = 1;
        uint32_t best[levels];
        Link left, right;
        Node(uint32_t b, uint32_t n) : base(b), length(n) {}
        uint32_t capacity(unsigned i) const {
            uint32_t pad = (-base) & ((4u << i) - 1);
            return length > pad ? length - pad : 0;
        }
    };
    Link root;
    static int height(const Link& t) { return t ? t->height : 0; }
    static void update(Node& n) {
        n.height = 1 + std::max(height(n.left), height(n.right));
        for (unsigned i = 0; i < levels; ++i)
            n.best[i] = std::max(n.capacity(i), std::max(n.left ? n.left->best[i] : 0,
                                                        n.right ? n.right->best[i] : 0));
    }
    static void rotate(Link& t, bool left) {
        Link p = std::move(left ? t->right : t->left);
        Link& inner = left ? p->left : p->right;
        (left ? t->right : t->left) = std::move(inner);
        update(*t);
        inner = std::move(t);
        update(*p);
        t = std::move(p);
    }
    static void change(Link& t, uint32_t base, uint32_t len) {
        if (!t) {
            if (!len) return;
            t = std::make_unique<Node>(base, len);
        } else if (base != t->base) {
            change(base < t->base ? t->left : t->right, base, len);
        } else if (len) {
            t->length = len;
        } else if (!t->left || !t->right) {
            Link child = std::move(t->left ? t->left : t->right);
            t = std::move(child);
            return;
        } else {
            Node* p = t->right.get();
            while (p->left) p = p->left.get();
            t->base = p->base;
            t->length = p->length;
            change(t->right, t->base, 0);
        }
        update(*t);
        const int d = height(t->left) - height(t->right);
        if (d > 1) {
            if (height(t->left->right) > height(t->left->left)) rotate(t->left, true);
            rotate(t, false);
        } else if (d < -1) {
            if (height(t->right->left) > height(t->right->right)) rotate(t->right, false);
            rotate(t, true);
        }
    }
public:
    void set(uint32_t base, uint32_t len) { change(root, base, len); }
    uint32_t find(uint32_t size, uint32_t align, bool top) const {
        unsigned i = __builtin_ctz(align) - 2;
        const Node* p = root.get();
        while (p && p->best[i] >= size) {
            auto first = (top ? p->right : p->left).get();
            if (first && first->best[i] >= size) p = first;
            else if (p->capacity(i) >= size) return p->base;
            else p = (top ? p->left : p->right).get();
        }
        return UINT32_MAX;
    }
};
