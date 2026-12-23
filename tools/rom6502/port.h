/* port.h - stands in for the emulator's headers when kernal.c is translated for the 6502 */
typedef unsigned char uint8_t;
typedef unsigned short uint16_t;
typedef unsigned int uint32_t;
typedef unsigned long uint64_t;
typedef unsigned long size_t;
typedef struct c64 c64;
typedef struct cpu6510 cpu6510;
typedef struct kernal_state kernal_state;
enum { CPU_FLAG_C = 1, CPU_FLAG_Z = 2, CPU_FLAG_I = 4, CPU_FLAG_D = 8, CPU_FLAG_B = 16, CPU_FLAG_N = 128 };
/* a function may simply wait here, interrupts go on by themselves */
#define BEGIN(level)
#define END return NEXT
#define UNTIL(cond) while (!(cond)) {}
#define PAUSE(cycles) delay(cycles)
#define DO(function) function
#define LET_IRQ_IN
