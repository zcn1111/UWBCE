#ifndef TEST_DECA_API_H
#define TEST_DECA_API_H
typedef int decaIrqStatus_t;
decaIrqStatus_t decamutexon(void);
void decamutexoff(decaIrqStatus_t saved);
#endif
