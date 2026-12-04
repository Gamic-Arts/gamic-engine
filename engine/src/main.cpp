#include "app/app.h"
#include "core/args.h"
#include "core/log.h"

#include <cstdio>

int main(int argc, char** argv)
{
    gamic::Args args;
    std::string error;
    if (!gamic::parse_args(argc, argv, args, &error))
    {
        std::fprintf(stderr, "error: %s\n\n%s", error.c_str(), gamic::usage_text());
        return gamic::kExitSetup;
    }
    if (args.help)
    {
        std::fputs(gamic::usage_text(), stdout);
        return gamic::kExitOk;
    }
    gamic::log_set_json(args.log_json);
    gamic::App app;
    return app.run(args);
}
