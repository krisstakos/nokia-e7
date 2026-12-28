#ifndef _PC_CARD_H_
#define _PC_CARD_H_



#define CARD_FLAG_PENDING_IO   1
#define CARD_FLAG_ERROR        2
#define CARD_FLAG_CHECK_NEEDED 4

void CardPcInit(void);
void CardPcKill(void);
int CardPcSave(void);
int CardPcLoad(void);
int CardPcFormat(void);
int CardControl(int op, int part_idx);

#endif /* _PC_CARD_H_ */
