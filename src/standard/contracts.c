#include <weivel/c/standard.h>

#include <weivel/contracts.h>

weivel_c_contracts_reader weivel_c_standard_contracts_reader(void) {
    weivel_c_contracts_reader reader;
    reader.read = weivel_standard_read_contracts;
    reader.named = weivel_standard_contract_named;
    reader.check = weivel_standard_library_check;
    reader.check_tables = weivel_standard_library_check_tables;
    reader.release = weivel_standard_contracts_release;
    return reader;
}
