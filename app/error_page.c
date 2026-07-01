#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "error_page.h"


static const char ERROR_PAGE_TEMPLATE[] =
    "<!DOCTYPE html>\n"
    "<html lang=\"en\">\n"
    "<head>\n"
    "<meta charset=\"UTF-8\">\n"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">\n"
    "<title>Whoa \xe2\x80\x94 Something Wiped Out</title>\n"
    "<style>\n"
    "  *, *::before, *::after { box-sizing: border-box; margin: 0; padding: 0; }\n"
    "  :root {\n"
    "    --sand:    #f5ead6;\n"
    "    --sand-dk: #e8d5b0;\n"
    "    --ocean:   #1a8fa0;\n"
    "    --ocean-dk:#136978;\n"
    "    --coral:   #e8533a;\n"
    "    --ink:     #1c1a17;\n"
    "    --muted:   #7a6e5f;\n"
    "    --tape:    #f7d44c;\n"
    "  }\n"
    "  body {\n"
    "    font-family: 'Georgia', 'Times New Roman', serif;\n"
    "    background-color: var(--sand);\n"
    "    background-image: repeating-linear-gradient(\n"
    "      0deg, transparent, transparent 38px,\n"
    "      rgba(180,155,110,0.13) 38px, rgba(180,155,110,0.13) 39px);\n"
    "    color: var(--ink);\n"
    "    min-height: 100vh;\n"
    "    display: flex;\n"
    "    align-items: center;\n"
    "    justify-content: center;\n"
    "    padding: 2rem 1rem;\n"
    "  }\n"
    "  .card {\n"
    "    background: #fffdf7;\n"
    "    border: 2.5px solid var(--ink);\n"
    "    border-radius: 4px;\n"
    "    max-width: 460px;\n"
    "    width: 100%;\n"
    "    position: relative;\n"
    "  }\n"
    "  .card::before {\n"
    "    content: '';\n"
    "    position: absolute;\n"
    "    top: -14px; left: 50%;\n"
    "    transform: translateX(-50%) rotate(-1.5deg);\n"
    "    width: 80px; height: 26px;\n"
    "    background: var(--tape);\n"
    "    opacity: 0.88;\n"
    "    border: 1px solid rgba(0,0,0,0.12);\n"
    "    z-index: 2;\n"
    "  }\n"
    "  .card-inner { padding: 2.2rem 2rem 2rem; text-align: center; }\n"
    "  .wave-rule {\n"
    "    width: 100%; height: 18px;\n"
    "    background: var(--ocean);\n"
    "    border-bottom: 2.5px solid var(--ink);\n"
    "    position: relative; overflow: hidden;\n"
    "  }\n"
    "  .wave-rule::after {\n"
    "    content: '';\n"
    "    position: absolute; bottom: -1px; left: -10px; right: -10px;\n"
    "    height: 12px; background: #fffdf7;\n"
    "    border-radius: 50% 50% 0 0 / 100% 100% 0 0;\n"
    "    transform: scaleX(1.1);\n"
    "  }\n"
    "  h1 {\n"
    "    font-family: 'Arial Black', 'Arial Bold', sans-serif;\n"
    "    font-size: 1.9rem; font-weight: 900;\n"
    "    letter-spacing: -0.02em; line-height: 1.1;\n"
    "    color: var(--ink); margin-bottom: 0.6rem;\n"
    "    text-transform: uppercase;\n"
    "  }\n"
    "  h1 span { color: var(--ocean); }\n"
    "  .subtitle {\n"
    "    font-size: 0.92rem; color: var(--muted);\n"
    "    line-height: 1.65; margin-bottom: 1.8rem; font-style: italic;\n"
    "  }\n"
    "  .error-block {\n"
    "    background: var(--sand); border: 2px solid var(--ink);\n"
    "    border-radius: 3px; padding: 0.9rem 1.1rem;\n"
    "    text-align: left; position: relative;\n"
    "  }\n"
    "  .error-block::before {\n"
    "    content: '\\25B6 error code';\n"
    "    display: block;\n"
    "    font-family: 'Arial Black', 'Arial Bold', sans-serif;\n"
    "    font-size: 0.58rem; font-weight: 900;\n"
    "    letter-spacing: 0.15em; text-transform: uppercase;\n"
    "    color: var(--ocean-dk); margin-bottom: 0.45rem;\n"
    "  }\n"
    "  .error-code {\n"
    "    font-family: 'Courier New', 'Consolas', monospace;\n"
    "    font-size: 0.95rem; font-weight: bold;\n"
    "    color: var(--coral); word-break: break-all; letter-spacing: 0.03em;\n"
    "  }\n"
    "  .divider { border: none; border-top: 2px dashed var(--sand-dk); margin: 1.8rem 0 1.4rem; }\n"
    "  .hint { font-size: 0.83rem; color: var(--muted); line-height: 1.65; }\n"
    "  .hint strong {\n"
    "    color: var(--ink);\n"
    "    font-family: 'Arial Black', 'Arial Bold', sans-serif;\n"
    "    font-size: 0.78rem; letter-spacing: 0.03em; text-transform: uppercase;\n"
    "  }\n"
    "  .footer-band {\n"
    "    background: var(--ocean); border-top: 2.5px solid var(--ink);\n"
    "    padding: 0.55rem 1rem;\n"
    "    display: flex; align-items: center; justify-content: center; gap: 6px;\n"
    "  }\n"
    "  .footer-band span {\n"
    "    font-family: 'Arial Black', 'Arial Bold', sans-serif;\n"
    "    font-size: 0.6rem; font-weight: 900;\n"
    "    letter-spacing: 0.18em; text-transform: uppercase;\n"
    "    color: #fffdf7; opacity: 0.85;\n"
    "  }\n"
    "  .dot {\n"
    "    width: 4px; height: 4px; border-radius: 50%;\n"
    "    background: rgba(255,255,255,0.45); display: inline-block;\n"
    "  }\n"
    "</style>\n"
    "</head>\n"
    "<body>\n"
    "<div class=\"card\" role=\"main\">\n"
    "  <div class=\"wave-rule\" aria-hidden=\"true\"></div>\n"
    "  <div class=\"card-inner\">\n"
    "    <h1><span>Wiped Out.</span></h1>\n"
    "    <p class=\"subtitle\">\n"
    "      Something got gnarly in the hardware and the page couldn&#39;t load.\n"
    "      Don&#39;t stress &mdash; it&#39;s usually a quick fix.\n"
    "    </p>\n"
    "    <div class=\"error-block\">\n"
    "      <div class=\"error-code\" id=\"error-code\">%%ERROR_CODE%%</div>\n"
    "    </div>\n"
    "    <hr class=\"divider\">\n"
    "    <p class=\"hint\">\n"
    "      Try <strong>power cycling</strong> the device and reconnect.\n"
    "      If it keeps wiping out, jot down that error code and reach out to support.\n"
    "    </p>\n"
    "  </div>\n"
    "  <div class=\"footer-band\" aria-hidden=\"true\">\n"
    "    <span class=\"dot\"></span>\n"
    "    <span>coaster</span>\n"
    "    <span class=\"dot\"></span>\n"
    "    <span>system diagnostics</span>\n"
    "    <span class=\"dot\"></span>\n"
    "  </div>\n"
    "</div>\n"
    "</body>\n"
    "</html>\n";

/* The placeholder string that gets replaced in the template. */
#define PLACEHOLDER     "%%ERROR_CODE%%"
#define PLACEHOLDER_LEN (sizeof(PLACEHOLDER) - 1)   /* excludes null terminator */


char *error_page_build(const char *error_code)
{
    size_t code_len     = strlen(error_code);
    size_t template_len = sizeof(ERROR_PAGE_TEMPLATE) - 1; /* excludes null terminator */

    /* Final length = template, minus placeholder, plus the actual code. */
    size_t out_len = template_len - PLACEHOLDER_LEN + code_len;

    char *out = malloc(out_len + 1); /* +1 for null terminator */
    if (!out) {
        return NULL;
    }

    /* Find the placeholder inside the template. */
    const char *split = strstr(ERROR_PAGE_TEMPLATE, PLACEHOLDER);
    size_t      head  = (size_t)(split - ERROR_PAGE_TEMPLATE);

    /* Copy: everything before the placeholder ... */
    memcpy(out, ERROR_PAGE_TEMPLATE, head);
    /* ... then the error code ... */
    memcpy(out + head, error_code, code_len);
    /* ... then everything after the placeholder. */
    const char *tail     = split + PLACEHOLDER_LEN;
    size_t      tail_len = template_len - head - PLACEHOLDER_LEN;
    memcpy(out + head + code_len, tail, tail_len);

    out[out_len] = '\0';
    return out;
}