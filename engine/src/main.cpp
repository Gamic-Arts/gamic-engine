#include "app/app.h"
#include "core/args.h"
#include "core/log.h"

#include <cstdio>

int main(int argc, char** argv) {
    vibe::Args args;
    std::string error;
    if (!vibe::parse_args(argc, argv, args, &error)) {
        std::fprintf(stderr, "error: %s\n\n%s", error.c_str(), vibe::usage_text());
        return vibe::kExitSetup;
    }
    if (args.help) {
        std::fputs(vibe::usage_text(), stdout);
        return vibe::kExitOk;
    }
    vibe::log_set_json(args.log_json);
    vibe::App app;
    return app.run(args);
}
