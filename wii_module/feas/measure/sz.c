#include <stdio.h>
#include "rc_runtime_types.h"
#include "rc_client.h"
int main(void){printf("condition %u operand %u memref %u condset %u trigger %u fp %u\n",(unsigned)sizeof(rc_condition_t),(unsigned)sizeof(rc_operand_t),(unsigned)sizeof(rc_memref_t),(unsigned)sizeof(rc_condset_t),(unsigned)sizeof(rc_trigger_t),(unsigned)sizeof(rc_fp_t));return 0;}
