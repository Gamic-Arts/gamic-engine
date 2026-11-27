function(gamic_set_warnings target)
    target_compile_options(${target} PRIVATE
        -Wall -Wextra -Wpedantic
        -Wshadow -Wconversion -Wno-sign-conversion
        -Wnon-virtual-dtor -Wold-style-cast -Wnull-dereference
        -Wimplicit-fallthrough
        -Wno-nested-anon-types -Wno-gnu-anonymous-struct
    )
endfunction()
