#ifndef SXC_MODELS_LOADTEST_H
#define SXC_MODELS_LOADTEST_H

#include <cstdint>

class CM2Scene;

// FlashWOW: the model load test (native M2 reading, phase 1). The console command
//   m2LoadTest <list.txt | folder | model.m2>
// loads every model it names through the world's model cache, a few at a time, and writes what became of each to
// Logs\M2LoadTest.log (readable, with the reasons) and Logs\M2LoadTest.csv (one row a model, to compare runs).
//
// A folder is searched for .m2 files; the client's name for each is its path after the patch folder it sits in (a
// folder named *.mpq), so Data\patch-t.mpq\creature\murloc\murloc.m2 is loaded as creature\murloc\murloc.m2. A
// list holds one client name or file path a line (# starts a comment). The test runs only in the world: the world
// frame pumps it each frame. "m2LoadTest stop" ends a run early.
namespace SXC::Models {
    int32_t CCommand_M2LoadTest(const char* command, const char* arguments);
    void LoadTestPump(CM2Scene* scene);
}

#endif
