#pragma once
#include <stdint.h>
typedef struct { int Instance; } UART_HandleTypeDef;
#define HAL_OK 0
#define HAL_GetTick() 10u
#define HAL_UART_Receive_IT(h,b,n) ((void)0)
#define __HAL_UART_CLEAR_PEFLAG(h) ((void)0)
#define __HAL_UART_CLEAR_FEFLAG(h) ((void)0)
#define __HAL_UART_CLEAR_NEFLAG(h) ((void)0)
#define __HAL_UART_CLEAR_OREFLAG(h) ((void)0)
#define __get_PRIMASK() 0u
#define __disable_irq() ((void)0)
#define __set_PRIMASK(mask) ((void)(mask))
int HAL_UART_Transmit_IT(UART_HandleTypeDef*, uint8_t*, uint16_t);

typedef int HAL_StatusTypeDef;
typedef struct { uint32_t TypeErase, PageAddress, NbPages; } FLASH_EraseInitTypeDef;
#define HAL_ERROR 1
#define FLASH_TYPEERASE_PAGES 0
#define FLASH_TYPEPROGRAM_WORD 0
#define HAL_FLASH_Unlock() HAL_OK
#define HAL_FLASH_Lock() ((void)0)
