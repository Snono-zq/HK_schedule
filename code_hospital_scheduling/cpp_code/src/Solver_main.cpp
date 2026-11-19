#include "BranchBound.h"
#include "DataReader.h"
#include "PreProcessing.h"
#include "SaveOutput.h"

int main(const int argc, char* argv[]) {
    DataReader reader;
    reader.main_data_reader(argc, argv);

    PreProcessing processing;
    processing.main_preprocessing(reader);

    BranchBound bb;
    bb.main_branch_bound(processing, reader);

    SaveOutput save;
    save.main_save_output(bb, processing, reader);
    return 0;
}
