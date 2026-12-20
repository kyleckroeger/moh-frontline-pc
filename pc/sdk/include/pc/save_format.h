/* Saves in the GameCube's byte order (pc/save/save_format.cpp). */
#ifndef PC_SAVE_FORMAT_H
#define PC_SAVE_FORMAT_H

/* The shell's save data (CShellMenu from its start to m_crc, size bytes), copied into a buffer of the port's and
 * turned into the GameCube's byte order and bit-field order: a saved game's bytes as the original writes them.
 * The CRC is left to the caller. */
unsigned char* pcSaveToGameCube(const void* shell, unsigned int size);
/* The reverse, in place: a save the original (or the port) wrote, read into data, to the port's order. */
void pcSaveFromGameCube(unsigned char* data, unsigned int size);

/* A big-endian 32-bit word, and storing one. */
unsigned int pcSaveLoadBE32(const unsigned char* p);
void pcSaveStoreBE32(unsigned char* p, unsigned int value);

#endif
