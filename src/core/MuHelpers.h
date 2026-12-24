#pragma once
#ifdef MOREAD_HAS_MUPDF
#include <QString>
#include <type_traits>
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

namespace mread::nativepdf {
// MuPDF uses longjmp. Each boundary below encloses one C call only, so no
// QString, vector or other non-trivial C++ lifetime is crossed by a jump.
template<typename F>
auto invoke(fz_context *ctx, F call)
{
    using R = std::invoke_result_t<F>;
    static_assert(std::is_trivially_destructible_v<F>);
    if constexpr (std::is_void_v<R>) {
        fz_try(ctx) { call(); }
        fz_catch(ctx) { int code; throw QString::fromUtf8(fz_convert_error(ctx, &code)); }
    } else {
        static_assert(std::is_trivially_copyable_v<R>);
        R result{};
        fz_var(result);
        fz_try(ctx) { result = call(); }
        fz_catch(ctx) { int code; throw QString::fromUtf8(fz_convert_error(ctx, &code)); }
        return result;
    }
}
#define MU(expr) ::mread::nativepdf::invoke(ctx, [&] { return (expr); })

inline QString stringOf(const char *s) { return s ? QString::fromUtf8(s) : QString(); }

inline pdf_obj *get(fz_context *ctx, pdf_obj *object, const char *key)
{
    return MU(pdf_dict_gets(ctx, object, key));
}
inline QString name(fz_context *ctx, pdf_obj *object, const char *key)
{
    auto *v = get(ctx, object, key);
    return v ? stringOf(MU(pdf_to_name(ctx, v))) : QString();
}
inline QString text(fz_context *ctx, pdf_obj *object, const char *key)
{
    auto *v = get(ctx, object, key);
    if (!v || !MU(pdf_is_string(ctx, v))) return {};
    return stringOf(MU(pdf_to_text_string(ctx, v)));
}
inline int ref(fz_context *ctx, pdf_obj *object) { return MU(pdf_to_num(ctx, object)); }
} // namespace mread::nativepdf
#endif
