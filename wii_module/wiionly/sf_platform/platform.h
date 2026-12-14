/* SoftFloat 3e platform settings for the Wii's Starlet (ARM926, big-endian,
 * Thumb): no LITTLEENDIAN, no inlined primitives (the s_*.c files supply
 * them), no CLZ builtin (Thumb-1 would call libgcc), single-threaded state. */
#define INLINE static inline
#define THREAD_LOCAL
