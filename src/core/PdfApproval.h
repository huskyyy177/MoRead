#pragma once
#include "MuHelpers.h"
#ifdef MOREAD_HAS_MUPDF
#include <array>

namespace mread::nativepdf {
// Structural eligibility only. No trust or signature validity is inferred.
// A non-empty FieldMDP or an unrecognised transform is never overridden.
inline qint64 approvalEnd(fz_context *ctx, pdf_obj *field, pdf_obj *value, qint64 bytes)
{
    const auto filter = name(ctx,value,"SubFilter");
    if (!field || !value || !ref(ctx,field) ||
        (filter != u"adbe.pkcs7.detached" && filter != u"ETSI.CAdES.detached") ||
        name(ctx,value,"Type") == u"DocTimeStamp" ||
        MU(pdf_dict_gets_inheritable(ctx,field,"Lock")) ||
        MU(pdf_dict_gets_inheritable(ctx,field,"SV"))) return 0;
    auto *rules = get(ctx,value,"Reference");
    if (rules) {
        const int count = MU(pdf_array_len(ctx,rules));
        if (!MU(pdf_is_array(ctx,rules)) || count > 32) return 0;
        for (int i = 0; i < count; ++i) {
            auto *rule = MU(pdf_array_get(ctx,rules,i));
            auto *params = get(ctx,rule,"TransformParams");
            auto *fields = get(ctx,params,"Fields");
            if (name(ctx,rule,"TransformMethod") != u"FieldMDP" ||
                name(ctx,params,"Action") != u"Include" || get(ctx,params,"P") ||
                !MU(pdf_is_array(ctx,fields)) || MU(pdf_array_len(ctx,fields)) != 0) return 0;
        }
    }
    auto *ranges = get(ctx,value,"ByteRange");
    if (MU(pdf_array_len(ctx,ranges)) != 4) return 0;
    std::array<qint64,4> positions{};
    for (int i = 0; i < 4; ++i) {
        auto *entry = MU(pdf_array_get(ctx,ranges,i));
        if (!MU(pdf_is_int(ctx,entry))) return 0;
        positions[i] = MU(pdf_to_int64(ctx,entry));
    }
    const auto [start, first, second, size] = positions;
    if (start || first < 8 || second <= first || second > bytes || size <= 0 ||
        size > bytes-second || second-first > (16 << 20)) return 0;
    size_t length = 0;
    auto *container = get(ctx,value,"Contents");
    const auto *contents = MU(pdf_to_string(ctx,container,&length));
    if (!contents || length < 8 || length > (8u << 20) || length*2+2 > size_t(second-first)) return 0;
    return second+size;
}
} // namespace mread::nativepdf
#endif
