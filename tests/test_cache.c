#include <malloc.h>

void test_cache_invalidate(TestContext *ctx) {
	// Interrupts causing other code to run can easily invalidate cache and make
	// this test useless. So we need them disabled while running this.
	disable_interrupts();
	DEFER(enable_interrupts());

	const int BUF_SIZE = 64;
	// The data cache is direct-mapped (8 KiB of 16-byte lines). A line of
	// buf that has the cache index of any datum touched between the fill
	// and the check (a stack slot of this frame or of memset,
	// data_cache_hit_writeback_invalidate and dma_read, or a variable
	// that dma_read updates, such as the DMA queue) is evicted: written
	// back before the DMA lands, then reloaded with the DMA's data. The
	// test then fails for no reason but where the heap, the stack and
	// that datum happen to be, so any change to the size of the program
	// can make it fail or pass. Which indexes are taken is not known here,
	// so find a placement of buf that is free of them: allocate 8 KiB
	// more, and with each candidate index (starting half the cache away
	// from this frame, far from the stack) run the sequence once with
	// nothing invalidated (j=0), where all of buf must still hold the
	// cached fill. dma_read writes its message into the next slot of the
	// PI queue's ring (16 slots, spread over 16 or more cache lines): one
	// run uses only two slots, so repeat it 8 times to go round the ring. The
	// checks below are unchanged and run at the first placement that
	// passes; when none does, the test fails.
	uint8_t *area = memalign(16, BUF_SIZE + 8192);
	DEFER(free(area));

	pi_addr_t rom = dfs_rom_addr("counter.dat");
	ASSERT(rom != 0, "counter.dat not found");

	uint8_t *buf = area;
	bool intact = false;
	for (int p=0;p<32;p++) {
		uintptr_t want = ((uintptr_t)__builtin_frame_address(0) + 0x1000 + p*0x40) & 0x1FF0;
		buf = area + ((want - ((uintptr_t)area & 0x1FF0)) & 0x1FF0);

		intact = true;
		for (int r=0;r<8 && intact;r++) {
			memset(buf, 0xA0, BUF_SIZE);
			for (int i=0;i<BUF_SIZE;i++) buf[i] += 0xA;
			data_cache_hit_writeback_invalidate(buf, 0);
			dma_read(UncachedAddr(buf), rom, 32);
			dma_read(UncachedAddr(buf+32), rom, 32);

			for (int i=0;i<BUF_SIZE;i++) if (buf[i] != 0xAA) intact = false;
		}
		if (intact) break;
	}
	ASSERT(intact, "no placement of buf keeps its cached data over a DMA with nothing invalidated");

	// First 32 bytes of counter.dat (incrementing sequence).
	static const uint8_t counter32[32] = {
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
		0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
		0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
		0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
	};
	const char *aaa = "\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa\xaa";

	for (int i=0;i<32;i++) {
		for (int j=0;j<32;j++) {

			// Read/write the whole buffer through cache,
			// so it's all populated in D-Cache.
			memset(buf, 0xA0, BUF_SIZE);
			for (int i=0;i<BUF_SIZE;i++) buf[i] += 0xA;

			// Writeback+Invalidate buf[i..i+j]. Now only
			// those lines should be invalidated.
			data_cache_hit_writeback_invalidate(buf+i, j);
			
			// Read from ROM (counter.dat)
			dma_read(UncachedAddr(buf), rom, 32);
			dma_read(UncachedAddr(buf+32), rom, 32);

			// For each cache-line, check whether the contents
			// match what we would expect from it:
			//  * Invalidated: we should see the data read from ROM
			//  * Not invalidated: we should see the 0xAA fill in the cache
			for (int c=0;c<4;c++) {
				bool should_be_invalidated = (j!=0) && (c >= i/16 && c <= (i+j-1)/16);

				// NOTE: ASSERT_EQUAL_MEM would do the byte-by-byte check for us
				// but it does touch the stack a lot, and that can invalidate
				// cachelines. We do the check here inline so that we don't
				// touch memory. If there's a failure, we can fallback on
				// ASSERT_EQUAL_MEM to provide error reporting.
				if (should_be_invalidated) {
					for (int k=0;k<16;k++) {
						if (buf[c*16+k] != counter32[c%2*16+k]) {
							ASSERT_EQUAL_MEM(buf+c*16, counter32+c%2*16, 16,
								"unexpected data in invalidated cacheline %d (%d/%d)", c, i, j);
						}
					}
				} else {
					for (int k=0;k<16;k++) {
						if (buf[c*16+k] != (uint8_t)aaa[k]) {
							ASSERT_EQUAL_MEM(buf+c*16, (uint8_t*)aaa, 16,
								"unexpected data in not-invalidated cached cacheline %d (%d/%d)", c, i, j);
						}
					}
				}
			}
		}
	}
}
