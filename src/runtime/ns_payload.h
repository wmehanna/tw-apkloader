#ifndef TW_NS_PAYLOAD_H
#define TW_NS_PAYLOAD_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

/* What an NSNumber was created from; property lists must keep the distinction. */
enum { NS_NUMBER_INTEGER = 0, NS_NUMBER_REAL = 1, NS_NUMBER_BOOL = 2 };

/* Instance layout shared by the Foundation bridge objects. */
struct NSOpaquePayload {
    void        *isa;
    void        *target;
    const char  *selector;
    void        *object;
    size_t       stack_size;    /* NSThread stack size, or the NS_NUMBER_* kind */
    int64_t      num_i64;
    double       num_f64;
    double       date_ref;
    std::string *str_val;
    std::vector<std::string> *set_items;
    std::vector<void *> *set_objs;
    size_t enum_index;
};

#endif
