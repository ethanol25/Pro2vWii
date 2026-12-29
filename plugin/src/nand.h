#pragma once

#include <mocha/mocha.h>

// p2cmpt:/ is the wii nand
inline MochaUtilsStatus MountWiiNand()
{
    constexpr char kPath[] = "/vol/storage_slccmpt01";
    const auto result = Mocha_MountFS("p2cmpt", "/dev/slccmpt01", kPath);
    // ftpiiu may have it mounted
    if (result == MOCHA_RESULT_ALREADY_EXISTS)
        return Mocha_MountFS("p2cmpt", nullptr, kPath);
    return result;
}
