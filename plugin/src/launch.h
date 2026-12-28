#pragma once

// stages our c2w and patches iosu
// false = don't launch, armed = our c2w runs
bool ArmLaunch(bool &armed);

// only the fake remotes, vc saves its list early
bool ArmRemotes();

// undo everything
bool DisarmLaunch();
