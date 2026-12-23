/**
 * @file
 * @author Dominik Loidolt (dominik.loidolt@univie.ac.at)
 * @date   2025
 * @copyright GPL-2.0
 *
 * @brief Data Compression Encoder Implementation
 *
 *
 * How the Golomb encoder works
 *
 * golomb_codeword() does not build the codewords the textbook way. For a symbol
 * s, it only does this:
 *
 *   g        = ((s + group_bias) * recip) >> 32
 *   codeword = s + offsets[g]
 *   length   = b + 1 + g
 *
 * golomb_init() prepares group_bias, recip and offsets[]. The steps below
 * explain where they come from and why the result is the Golomb code. All
 * examples use m = 5.
 *
 *   m        Golomb parameter (g_par), from 1 to 2^16 - 1
 *   b        floor(log2(m)) (g_par_log2)
 *   base     2 << b, the smallest power of two larger than m
 *   cutoff   base - m
 *   s        symbol to encode (step 6)
 *   g        group of the symbol (step 2)
 *
 * In the formulas, / is the exact division. floor() rounds down to a whole
 * number, so floor(x / y) is what x / y gives in C.
 *
 *
 * 1. The textbook code
 *
 * Divide s by m to get the quotient q = floor(s / m) and the remainder
 * r = s - q * m. The codeword is q ones, a zero, and then the remainder:
 *
 *   r <  cutoff:   r in b bits                  (short remainder)
 *   r >= cutoff:   r + cutoff in b + 1 bits     (long remainder)
 *
 * For m = 5, we have b = 2, base = 8 and cutoff = 3:
 *
 *    s | q r | codeword | as a number | length | group
 *   ---------------------------------------------------
 *    0 | 0 0 |    0|00  |      0      |    3   |   0
 *    1 | 0 1 |    0|01  |      1      |    3   |   0
 *    2 | 0 2 |    0|10  |      2      |    3   |   0
 *   ---------------------------------------------------
 *    3 | 0 3 |    0|110 |      6      |    4   |   1
 *    4 | 0 4 |    0|111 |      7      |    4   |   1
 *    5 | 1 0 |   10|00  |      8      |    4   |   1
 *    6 | 1 1 |   10|01  |      9      |    4   |   1
 *    7 | 1 2 |   10|10  |     10      |    4   |   1
 *   ---------------------------------------------------
 *    8 | 1 3 |   10|110 |     22      |    5   |   2
 *    9 | 1 4 |   10|111 |     23      |    5   |   2
 *   10 | 2 0 |  110|00  |     24      |    5   |   2
 *   11 | 2 1 |  110|01  |     25      |    5   |   2
 *   12 | 2 2 |  110|10  |     26      |    5   |   2
 *   ---------------------------------------------------
 *   13 | 2 3 |  110|110 |     54      |    6   |   3
 *
 * This needs a division, a comparison with cutoff, and some bit twiddling to
 * put the two parts together. The next steps get rid of most of this work.
 *
 *
 * 2. Groups of equal length
 *
 * Put all symbols with the same codeword length into a group. The table shows
 * that group 0 has cutoff symbols and every other group has m symbols. The
 * codewords of group g have b + 1 + g bits. Within a group, the codewords count
 * up by one, just like the symbols.
 *
 * This is true for every m. Group 0 holds the short remainders of q = 0. Every
 * other group g holds the long remainders of q = g - 1, followed by the short
 * remainders of q = g. These have the same length: the unary part gets one bit
 * longer, the remainder one bit shorter. The counting also goes on from the
 * long to the short remainders. The last long remainder is all ones, so adding
 * one carries into the unary part:
 *
 *   s = 4:  0|111    + 1  =    s = 5:  10|00
 *
 *
 * 3. One offset per group
 *
 * Within a group, the symbol and the codeword both go up by one. So their
 * difference is the same for the whole group:
 *
 *   codeword = s + offsets[g]
 *
 *   group 0:   s =  0..2     codeword =  0..2     offset =  0
 *   group 1:   s =  3..7     codeword =  6..10    offset =  3
 *   group 2:   s =  8..12    codeword = 22..26    offset = 14
 *
 * To get the offset, look at the first symbol of the group. Group 0 starts with
 * symbol 0 and codeword 0, so its offset is 0. Before group g >= 1 there are
 * group 0 and g - 1 groups of m symbols:
 *
 *   first symbol  =  cutoff + (g - 1) * m
 *
 * This symbol has q = g - 1 and r = cutoff, which is a long remainder, see
 * step 1. So its codeword is g - 1 ones, a zero, and 2 * cutoff in b + 1 bits.
 * The zero and the remainder take b + 2 bits, so the ones are shifted up by
 * b + 2. With cutoff = (2 << b) - m, most of it cancels out:
 *
 *   first codeword = (((1 << (g - 1)) - 1) << (b + 2)) + 2 * cutoff
 *                  = (1 << (b + g + 1)) - (1 << (b + 2)) + 2 * cutoff
 *                  = (1 << (b + g + 1)) - (1 << (b + 2)) + (4 << b) - 2 * m
 *                  = (1 << (b + g + 1)) - 2 * m
 *
 *   offsets[g] = first codeword - first symbol
 *              = (1 << (b + g + 1)) - 2 * m - (cutoff + (g - 1) * m)
 *              = (1 << (b + g + 1)) - 2 * m - ((2 << b) - m + (g - 1) * m)
 *              = (2 << (b + g)) - (2 << b) - g * m   // base = 2 << b
 *              = (base << g) - base - g * m
 *
 * For g = 0 this gives 0, so group 0 needs no special case. For 32-bit
 * codewords, base << g is 2^32 and wraps around to 0. The offset is still
 * right, as the subtraction wraps around as well.
 *
 *
 * 4. Finding the group
 *
 * If all groups had m symbols, the group would be floor(s / m). Only group 0 is
 * too short, by m - cutoff symbols. Adding them to s fills up group 0:
 *
 *   g = floor((s + m - cutoff) / m)
 *
 * For m = 5, m - cutoff is 2, and every group now starts at a multiple of 5:
 *
 *   s       0  1  2 |  3  4  5  6  7 |  8  9 10 11 12 | 13
 *   s + 2   2  3  4 |  5  6  7  8  9 | 10 11 12 13 14 | 15
 *   g       0  0  0 |  1  1  1  1  1 |  2  2  2  2  2 |  3
 *
 *
 * 5. Rice codes
 *
 * If m is a power of two, the code is called a Rice code. Then cutoff = m, so
 * there are no long remainders and all groups have m symbols. Nothing has to be
 * added to s, the group is the quotient, and a shift does the division:
 *
 *   g = floor(s / m) = s >> b
 *
 * The offsets are the same as in step 3. The first symbol of group g is g * m,
 * so q = g and r = 0. Its codeword is g ones, a zero, and the remainder 0 in
 * b bits. As 1 << (b + 1) = 2 * m, this gives the same first codeword:
 *
 *   first codeword = (((1 << g) - 1) << (b + 1)) + 0         // r = 0
 *                  = (1 << (b + g + 1)) - (1 << (b + 1))
 *                  = (1 << (b + g + 1)) - 2 * m
 *
 *
 * 6. Golomb Zero and Golomb Multi
 *
 * Golomb Multi encodes the mapped value v as the symbol s = v. Golomb Zero
 * keeps symbol 0 free to mark an outlier, so it encodes v as s = v + 1. The
 * callers of golomb_codeword() add the 1.
 *
 * The codeword of symbol 0 is b + 1 zero bits. For an outlier, encode_mapped()
 * writes them together with the unencoded value, in b + 1 + n_bits bits.
 *
 *
 * 7. Dividing with a multiplication
 *
 * On the GR712RC, a division takes 35 cycles and a multiplication 4. So instead
 * of dividing by m, we multiply by 1 / m. An integer cannot hold 1 / m, so
 * scale it up by N = 2^32 and the product down again. With d = s + m - cutoff
 * from step 4:
 *
 *   d / m = d * (N / m) / N
 *
 * Dividing by N is free. It takes the high word of the 64-bit product, which
 * umul on SPARC V8 stores in the Y register.
 *
 * N / m is not a whole number (unless it is a Rice code, which does not need
 * it). So we use the nearest integer R, called recip in the code. Its rounding
 * error is e:
 *
 *   R = N / m + e,   |e| <= 1/2
 *
 * For m = 5, N / m = 858993459.2, so R = 858993459 and e = -0.2. With R instead
 * of N / m, the result is off by d * e / N:
 *
 *   d * R / N = d * (N / m + e) / N = d / m + d * e / N
 *
 * When does rounding this down still give the group g = floor(d / m)? Let j be
 * the remainder of d / m, so d = g * m + j with 0 <= j <= m - 1. Then
 *
 *   d * R / N = g + j / m + d * e / N
 *
 * As g is a whole number, rounding down gives g exactly if
 *
 *   0 <= j / m + d * e / N < 1
 *
 * R rounded up (e > 0): nothing is negative, so only the upper limit matters.
 * The worst case is the largest remainder j = m - 1, with j / m = 1 - 1/m:
 *
 *   1 - 1/m + d * e / N < 1     <=>     d * e / N < 1/m
 *
 * R rounded down (e < 0): now d * e / N is negative. For j = 0, the sum is
 * below 0 and we always get the group below. So we use d + 1 instead of d
 * (round = 1 in the code). This turns j into j + 1:
 *
 *   0 <= (j + 1) / m + (d + 1) * e / N < 1
 *
 * The upper limit always holds, as (j + 1) / m is at most 1 and e is negative.
 * For the lower limit, the worst case is j = 0:
 *
 *   0 <= 1/m - (d + 1) * |e| / N     <=>     (d + 1) * |e| / N <= 1/m
 *
 * So both cases are right if (d + 1) * |e| / N < 1/m. This is always true. The
 * symbol s is at most 2^16 and m - cutoff at most 2^16 - 2, so d + 1 < 2^17.
 * With |e| <= 1/2 and m < 2^16:
 *
 *   (d + 1) * |e| / N  <  2^17 * 1/2 / 2^32  =  1 / 2^16  <  1/m
 *
 * This needs |e| <= 1/2. If we always rounded up, e could be almost 1. For
 * m = 46508, e would be 0.9999, and symbol 65535 would get group 2 instead
 * of 1.
 *
 * How does golomb_init() find the nearest integer? N does not fit into 32 bits,
 * but N - 1 = UINT32_MAX does. Dividing it by m gives a quotient k and a
 * remainder. Adding 1 to the remainder turns N - 1 into N:
 *
 *   N - 1 = k * m + UINT32_MAX % m          // k = UINT32_MAX / m in C
 *   N     = k * m + rem                     // rem = UINT32_MAX % m + 1
 *   N / m = k + rem / m                     // 0 < rem / m <= 1
 *
 * So N / m lies between k and k + 1. Rounded up, it is recip_up = k + 1, and
 * rounded down, it is recip_up - 1. The error e = R - N / m of the two is
 * 1 - rem / m and -rem / m. We take the one with |e| <= 1/2:
 *
 *   rem / m >= 1/2:   R = recip_up,       e = 1 - rem / m,   round = 0
 *   rem / m <  1/2:   R = recip_up - 1,   e = -rem / m,      round = 1
 *
 * The code checks 2 * rem >= m, which is the same without a fraction.
 *
 * For m = 5, rem / m = 0.2, so R is rounded down and round = 1. Without round,
 * s = 3 (d = 5) would give 5 * R / N = 0.9999999998, which is group 0 instead
 * of 1.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "encoder.h"
#include "iwt.h"
#include "../cmp.h"
#include "../common/bitstream_writer.h"
#include "../common/err_private.h"
#include "../common/bithacks.h"
#include "../common/compiler.h"
#include "../common/golomb.h"
#include "../common/common_preprocess.h"
#include "../common/sample_reader.h"

enum {
	CMP_MAX_BITS_ZERO_ESCAPE =
		31 - __builtin_clz((uint32_t)CMP_MAX_GOLOMB_PAR) + 1 + CMP_NUM_BITS_PER_SAMPLE,
	/* In the worst case, each sample is encoded as an escape (max codeword + raw sample bits) */
	CMP_MAX_BITS_MULTI_ESCAPE = CMP_GOLOMB_MAX_CODEWORD_BITS + CMP_NUM_BITS_PER_SAMPLE,
	CMP_MAX_BITS_PER_SAMPLE = CMP_MAX(CMP_MAX_BITS_ZERO_ESCAPE, CMP_MAX_BITS_MULTI_ESCAPE)
};


struct cmp_encoder {
	/*
	 * Codeword minus symbol for each Golomb group, see golomb_init(). The array is
	 * not in the struct, so that a copy of the struct stays small.
	 */
	const uint32_t *offsets;
	enum cmp_encoder_type encoder_type;   /* Algorithm used for encoding samples */
	uint32_t g_par;                       /* Golomb parameter */
	uint32_t g_par_log2;                  /* Precomputed log2(g_par) for performance */
	uint32_t outlier;                     /* Threshold value for encoding outliers */
	uint32_t n_bits;                      /* Number of bits to encode */
	enum cmp_preprocessing preprocessing; /* Preprocessing method */
	uint32_t group_bias;                  /* Added before the non-Rice group division */
	uint32_t recip;                       /* 2^32 / g_par rounded to nearest (non-Rice) */
	uint32_t pair_limit;                  /* Smaller values have codewords of <= 16 bits */
	uint32_t sample_weight;               /* CMP_MAX_MODEL_RATE - model_rate (MODEL) */
};


static uint32_t golomb_init(struct cmp_encoder *enc, uint32_t offsets[CMP_GOLOMB_MAX_CODEWORD_BITS],
			    uint32_t g_par, uint32_t outlier)
{
	uint32_t base, g;

	uint32_t const m = g_par;
	uint32_t const b = ilog2(m);

	if (g_par < CMP_MIN_GOLOMB_PAR || g_par > CMP_MAX_GOLOMB_PAR)
		return CMP_ERROR(PARAMS_INVALID);

	base = 2U << b; /* cutoff + m */
	enc->g_par = m;
	enc->g_par_log2 = b;

	if (is_power_of_two(m)) {
		/* Step 5: Rice codes get the group with a shift, these are not used */
		enc->recip = 0;
		enc->group_bias = 0;
	} else {
		/* Step 7: R = N / m rounded to nearest */
		uint32_t const recip_up = (UINT32_MAX / m) + 1; /* = ceil(N / m) */
		uint32_t const rem = (UINT32_MAX % m) + 1;      /* N / m = recip_up - 1 + rem / m */
		uint32_t round;

		if (2 * rem >= m) {
			/* Round up */
			enc->recip = recip_up;
			round = 0;
		} else {
			/* Round down, and add 1 to d to correct for the too small R */
			enc->recip = recip_up - 1;
			round = 1;
		}

		/* Steps 4 and 7: m - cutoff and round */
		enc->group_bias = (2U * m) - base + round;
	}

	/* Step 3: codeword minus symbol for each group */
	for (g = 0; g < CMP_GOLOMB_MAX_CODEWORD_BITS - b; g++)
		offsets[g] = (base << g) - base - (g * m);
	enc->offsets = offsets;

	if (enc->encoder_type == CMP_ENCODER_GOLOMB_ZERO)
		outlier = golomb_optimal_outlier_zero(m, enc->n_bits);

	/* ensure we do not Golomb-encode too large values */
	enc->outlier = min_u32(outlier, golomb_upper_bound(m, enc->encoder_type, enc->n_bits));
	if (enc->outlier == 0)
		return CMP_ERROR(PARAMS_INVALID);

	enc->pair_limit = golomb_pair_limit(enc->encoder_type, m, enc->outlier);

	return CMP_ERROR(NO_ERROR);
}


/**
 * @brief Forms a codeword according to the Golomb code
 *
 * See the comment at the top of this file for how this works.
 *
 * @param enc		initialised Golomb encoder
 * @param symbol	symbol to encode
 * @param rice		non-zero if the Golomb parameter is a power of two
 * @param cw		pointer where the codeword is stored
 *
 * @returns the length of the codeword in bits
 */

static __inline unsigned int golomb_codeword(const struct cmp_encoder *enc, uint32_t symbol,
					     int rice, uint32_t *cw)
{
	uint32_t const b = enc->g_par_log2;
	uint32_t g;

	if (rice) {
		/* Step 5: the group is the quotient. */
		g = symbol >> b;
	} else {
		uint32_t const d = symbol + enc->group_bias;

		/* Step 7: divide by m with a multiplication. */
		g = (uint32_t)(((uint64_t)d * enc->recip) >> 32);
	}

	/* Step 3: one offset per group */
	*cw = symbol + enc->offsets[g];

	/* Step 2: group g has b + 1 + g bits. */
	return b + 1 + g;
}


/* Number of bits of the values that the encoder gets */
static unsigned int encoder_value_bits(const struct cmp_setup *setup, enum cmp_type dtype)
{
	/*
	 * Using UNCOMPRESSED with preprocessing is mainly useful for testing
	 * the preprocessing. Write the int16_t preprocessing output as 16-bit
	 * big endian values to keep the output format consistent (also for
	 * RAW12 data).
	 */
	if (setup->preprocessing != CMP_PREPROCESS_NONE &&
	    setup->encoder_type == CMP_ENCODER_UNCOMPRESSED)
		return 16;

	return preprocessing_get_output_bits(setup->preprocessing, dtype);
}


/* The caller provides the memory for offsets, which must live as long as enc. */
static uint32_t cmp_encoder_init(struct cmp_encoder *enc,
				 uint32_t offsets[CMP_GOLOMB_MAX_CODEWORD_BITS],
				 struct cmp_setup *s, enum cmp_type dtype)
{
	uint32_t ret;

	if (!enc)
		return CMP_ERROR(INT_ENCODER);
	memset(enc, 0, sizeof(*enc));

	if (!s)
		return CMP_ERROR(INT_ENCODER);

	enc->encoder_type = s->encoder_type;
	enc->n_bits = encoder_value_bits(s, dtype);
	enc->preprocessing = s->preprocessing;
	enc->sample_weight = CMP_MAX_MODEL_RATE - s->model_rate;

	switch (enc->encoder_type) {
	case CMP_ENCODER_UNCOMPRESSED:
		break;

	case CMP_ENCODER_GOLOMB_ZERO:
	case CMP_ENCODER_GOLOMB_MULTI:
		ret = golomb_init(enc, offsets, s->encoder_param, s->outlier);
		if (cmp_is_error_int(ret))
			return ret;
		break;

	default:
		return CMP_ERROR(PARAMS_INVALID);
	}

	/* Report the outlier that the encoder uses. */
	s->outlier = enc->outlier;
	return CMP_ERROR(NO_ERROR);
}


uint32_t cmp_encoder_params_check(enum cmp_encoder_type encoder_type, uint32_t encoder_param,
				  uint32_t outlier)
{
	struct cmp_encoder enc_dummy;
	uint32_t offsets[CMP_GOLOMB_MAX_CODEWORD_BITS];
	struct cmp_setup setup = { 0 };

	setup.preprocessing = CMP_PREPROCESS_NONE;
	setup.encoder_type = encoder_type;
	setup.encoder_param = encoder_param;
	setup.outlier = outlier;
	return cmp_encoder_init(&enc_dummy, offsets, &setup, CMP_I16);
}


/**
 * Map a signed integer to unsigned via ZigZag encoding
 *
 * @param value		signed integer to map
 * @param n_bits	number of bits needed to represent the highest possible
 *			value in range [1, 32]; 0 if treated as 32 bits
 *
 * This function maps negative values to odd numbers and nonnegative values to
 * even numbers: 0 -> 0, -1 -> 1, 1 -> 2, -2 -> 3, ...  value_MAX -> 2^n_bits - 2,
 *               value_MIN -> 2^n_bits - 1
 *
 * This is needed because Golomb code only works with unsigned values
 * @see https://stackoverflow.com/questions/4533076/google-protocol-buffers-zigzag-encoding
 *
 * @returns a ZigZag encoded unsigned integer
 */

static uint32_t map_to_unsigned(int32_t value, unsigned int n_bits)
{
	compile_time_assert((-1 >> 1) == -1, Arithmetic_shift_need);
	uint32_t const reg_mask = bitsizeof(value) - 1;

	/*
	 * The arithmetic right shift of a negative number (value >> (n_bits - 1))
	 * results in -1 (all bits set), and for a non-negative number, it
	 * results in 0.
	 */
	value = sign_extend(value, n_bits);
	return (((uint32_t)value << 1) ^ (uint32_t)(value >> ((n_bits - 1) & reg_mask)));
}


static __inline void add_bits32(struct bitstream_writer *bs, uint32_t value, unsigned int bits,
				int checked)
{
	if (checked)
		bitstream_add_bits32(bs, value, bits);
	else
		bitstream_add_bits32_unchecked(bs, value, bits);
}


/*
 * Append a mapped value, using an escape when needed. If checked is 0, the
 * caller must ensure the room with bitstream_can_add_unchecked().
 */
static ALWAYS_INLINE void encode_mapped(const struct cmp_encoder *enc, uint32_t mapped,
					enum cmp_encoder_type encoder_type, int rice, int checked,
					struct bitstream_writer *bs)
{
	unsigned int cw_len;
	uint32_t cw;

	if (mapped < enc->outlier) {
		/* Add 1 for non-outlier values to make space for 0 as escape symbol. */
		if (encoder_type == CMP_ENCODER_GOLOMB_ZERO)
			mapped++;
		cw_len = golomb_codeword(enc, mapped, rice, &cw);
		add_bits32(bs, cw, cw_len, checked);
	} else if (encoder_type == CMP_ENCODER_GOLOMB_ZERO) {
		/*
		 * A Golomb codeword of 0 indicates raw (unencoded) mapped data follows.
		 * Combine Golomb(0) and raw data into a single write for efficiency.
		 */
		compile_time_assert(CMP_MAX_BITS_ZERO_ESCAPE <= 32, zero_escape_too_large);
		add_bits32(bs, mapped, enc->g_par_log2 + 1 + enc->n_bits, checked);

	} else {
		/*
		 * Multi-escape:
		 * 1. Determine the "escape level" based on how many raw
		 *    bits are needed for diff = mapped - outlier.
		 *    level 0: 1-2 raw bits (including 0)
		 *    level 1: 3-4 raw bits
		 *    ...
		 * 2. Golomb-encode the escape_symbol = outlier + escape_level.
		 * 3. Append 'diff' using raw bits
		 */
		uint32_t const diff = mapped - enc->outlier;
		unsigned int const level = diff < 4 ? 0 : ilog2(diff) / 2;

		cw_len = golomb_codeword(enc, enc->outlier + level, rice, &cw);
		add_bits32(bs, cw, cw_len, checked);
		add_bits32(bs, diff, (level + 1) * 2, checked);
	}
}


/*
 * Append two mapped values. Two codewords of at most 16 bits each fit into one write.
 * The caller must ensure the room with bitstream_can_add_unchecked().
 */
static ALWAYS_INLINE void encode_mapped_pair(const struct cmp_encoder *enc, uint32_t x, uint32_t y,
					     enum cmp_encoder_type encoder_type, int rice,
					     struct bitstream_writer *bs)
{
	if (likely((x | y) < enc->pair_limit)) {
		/*
		 * Golomb Zero marks outliers with the symbol 0, so the symbols of all other
		 * values start at 1. Below pair_limit, there are no outliers.
		 */
		uint32_t const zero_esc_bias = encoder_type == CMP_ENCODER_GOLOMB_ZERO;
		uint32_t cw_x, cw_y;
		unsigned int cw_len_x, cw_len_y;

		x += zero_esc_bias;
		y += zero_esc_bias;

		/* About 2% faster than passing rice as an argument (GR712RC, BCC 2.3.1). */
		if (rice) {
			cw_len_x = golomb_codeword(enc, x, 1, &cw_x);
			cw_len_y = golomb_codeword(enc, y, 1, &cw_y);
		} else {
			cw_len_x = golomb_codeword(enc, x, 0, &cw_x);
			cw_len_y = golomb_codeword(enc, y, 0, &cw_y);
		}

		bitstream_add_bits32_unchecked(bs, (cw_x << cw_len_y) | cw_y, cw_len_x + cw_len_y);
	} else {
		encode_mapped(enc, x, encoder_type, rice, 0, bs);
		encode_mapped(enc, y, encoder_type, rice, 0, bs);
	}
}


/*
 * Encode whole blocks as long as the destination has room for them.
 * Returns the number of values encoded. MODEL updates the model of the
 * encoded values in place.
 *
 * If a caller passes constants for dtype and preprocessing, the compiler removes the
 * if branches for them from the loop. See DEFINE_PAIR_LOOP().
 */
static ALWAYS_INLINE uint32_t encode_pairs_loop(enum cmp_type dtype,
						enum cmp_preprocessing preprocessing,
						const struct cmp_encoder *encoder,
						const struct sample_desc *values, uint16_t *model,
						struct bitstream_writer *bs)
{
	enum {
		BLOCK_VALUES = 64,
		/* Worst case of a block: every value written as the longest escape */
		BLOCK_MAX_BITS = BLOCK_VALUES * CMP_MAX_BITS_PER_SAMPLE
	};

	unsigned int const n_bits = dtype == CMP_RAW12 ? 12 : 16;

	/*
	 * Work on local copies of the structs. Through the pointers the
	 * compiler has to load the members again for every pair, because
	 * writing the output might change them.
	 */
	struct bitstream_writer writer = *bs;
	struct cmp_encoder const enc = *encoder;
	const uint8_t *src = values->data;

	int const rice = is_power_of_two(enc.g_par);

	uint32_t last = 0; /* DIFF starts with a predictor of zero. */
	uint32_t i = 0;

	while (values->num_samples - i >= BLOCK_VALUES &&
	       bitstream_can_add_unchecked(&writer, BLOCK_MAX_BITS)) {
		uint32_t j;

		for (j = 0; j < BLOCK_VALUES; j += 2) {
			uint32_t a, b, x, y;

			src += sample_read_pair(src, dtype, &a, &b);
			switch (preprocessing) {
			case CMP_PREPROCESS_DIFF:
				x = a - last;
				y = b - a;
				last = b;
				break;
			case CMP_PREPROCESS_MODEL:
				x = a - model[0];
				y = b - model[1];
				model[0] = update_model((uint16_t)a, model[0], enc.sample_weight,
							dtype);
				model[1] = update_model((uint16_t)b, model[1], enc.sample_weight,
							dtype);
				model += 2;
				break;
			case CMP_PREPROCESS_NONE:
			case CMP_PREPROCESS_IWT:
			default:
				x = a;
				y = b;
				break;
			}

			x = map_to_unsigned((int32_t)x, n_bits);
			y = map_to_unsigned((int32_t)y, n_bits);
			encode_mapped_pair(&enc, x, y, enc.encoder_type, rice, &writer);
		}
		i += BLOCK_VALUES;
	}
	*bs = writer;
	return i;
}


/*
 * All block loops below are NOINLINE on purpose. Otherwise, GCC merges them into one
 * big function, where they share the registers. RAW12 DIFF is then 3% to 7% slower.
 */

/* For the rare combinations. Slower, because the if branches stay in the loop. */
static NOINLINE uint32_t encode_pairs_generic(const struct cmp_encoder *enc,
					      const struct sample_desc *values, uint16_t *model,
					      struct bitstream_writer *bs)
{
	return encode_pairs_loop(values->dtype, enc->preprocessing, enc, values, model, bs);
}


/*
 * The common combinations of data type and preprocessing get a loop of their own.
 * encode_pairs_loop() is inlined with constants, so the compiler removes the if
 * branches for them from the loop.
 */
#define DEFINE_PAIR_LOOP(name, dtype, preprocessing)                                     \
	static NOINLINE uint32_t name(const struct cmp_encoder *enc,                     \
				      const struct sample_desc *values, uint16_t *model, \
				      struct bitstream_writer *bs)                       \
	{                                                                                \
		return encode_pairs_loop(dtype, preprocessing, enc, values, model, bs);  \
	}

DEFINE_PAIR_LOOP(encode_pairs_16_none, CMP_I16, CMP_PREPROCESS_NONE) /* also U16 and IWT */
DEFINE_PAIR_LOOP(encode_pairs_16_diff, CMP_I16, CMP_PREPROCESS_DIFF) /* also U16 */
DEFINE_PAIR_LOOP(encode_pairs_i32_diff, CMP_I16_IN_I32, CMP_PREPROCESS_DIFF)
DEFINE_PAIR_LOOP(encode_pairs_raw12_diff, CMP_RAW12, CMP_PREPROCESS_DIFF)
DEFINE_PAIR_LOOP(encode_pairs_u16_model, CMP_U16, CMP_PREPROCESS_MODEL)
DEFINE_PAIR_LOOP(encode_pairs_i16_model, CMP_I16, CMP_PREPROCESS_MODEL)
DEFINE_PAIR_LOOP(encode_pairs_i32_model, CMP_I16_IN_I32, CMP_PREPROCESS_MODEL)


static uint32_t encode_pairs(const struct cmp_encoder *enc, const struct sample_desc *values,
			     uint16_t *model, struct bitstream_writer *bs)
{
	if (enc->encoder_type == CMP_ENCODER_UNCOMPRESSED)
		return 0;

	switch (enc->preprocessing) {
	case CMP_PREPROCESS_DIFF:
		switch (values->dtype) {
		case CMP_U16:
		case CMP_I16:
			return encode_pairs_16_diff(enc, values, model, bs);
		case CMP_I16_IN_I32:
			return encode_pairs_i32_diff(enc, values, model, bs);
		case CMP_RAW12:
			return encode_pairs_raw12_diff(enc, values, model, bs);
		}
		break;
	case CMP_PREPROCESS_NONE:
	case CMP_PREPROCESS_IWT: /* the coefficients are I16 and need nothing more */
		if (values->dtype == CMP_U16 || values->dtype == CMP_I16)
			return encode_pairs_16_none(enc, values, model, bs);
		break;
	case CMP_PREPROCESS_MODEL:
		switch (values->dtype) {
		case CMP_U16:
			return encode_pairs_u16_model(enc, values, model, bs);
		case CMP_I16:
			return encode_pairs_i16_model(enc, values, model, bs);
		case CMP_I16_IN_I32:
			return encode_pairs_i32_model(enc, values, model, bs);
		case CMP_RAW12:
			break;
		}
		break;
	}
	return encode_pairs_generic(enc, values, model, bs);
}


static void cmp_encoder_encode(const struct cmp_encoder *enc, int16_t value,
			       struct bitstream_writer *bs)
{
	int const rice = is_power_of_two(enc->g_par);
	uint32_t mapped;

	switch (enc->encoder_type) {
	case CMP_ENCODER_UNCOMPRESSED:
		bitstream_add_bits32(bs, (uint16_t)value, enc->n_bits);
		break;

	case CMP_ENCODER_GOLOMB_ZERO:
		mapped = map_to_unsigned(value, enc->n_bits);
		encode_mapped(enc, mapped, CMP_ENCODER_GOLOMB_ZERO, rice, 1, bs);
		break;

	case CMP_ENCODER_GOLOMB_MULTI:
		mapped = map_to_unsigned(value, enc->n_bits);
		encode_mapped(enc, mapped, CMP_ENCODER_GOLOMB_MULTI, rice, 1, bs);
		break;
	}
}


uint64_t cmp_encoder_max_compressed_size(uint32_t num_samples)
{
	uint64_t const max_bits = (uint64_t)num_samples * CMP_MAX_BITS_PER_SAMPLE;

	return div_round_up_u64(max_bits, 8);
}


/* fast shortcut for uncompressed data */
static void write_uncompressed(struct bitstream_writer *bs, const struct sample_desc *src_desc)
{
	switch (src_desc->dtype) {
	case CMP_I16:
	case CMP_U16:
		bitstream_add_be16_array(bs, src_desc->data, src_desc->num_samples);
		break;
	case CMP_I16_IN_I32:
		bitstream_add_be16_in_32_array(bs, src_desc->data, src_desc->num_samples);
		break;
	case CMP_RAW12:
	default:
		/*
		 * For the CMP_RAW12 byte format, the packed size is the actual size
		 * and does not depend on the platform. Copy it as a byte array.
		 */
		bitstream_add_bytes(bs, src_desc->data, get_packed_size(src_desc));
		break;
	}
}


/* Encode the values from i on one by one with checked writes. */
static void encode_singles(const struct cmp_encoder *enc, const struct sample_desc *values,
			   uint16_t *model, uint32_t i, struct bitstream_writer *bs)
{
	uint32_t previous = i > 0 ? sample_read_u16(values, i - 1) : 0;

	for (; i < values->num_samples; i++) {
		uint32_t const sample = sample_read_u16(values, i);
		uint32_t residual;

		switch (enc->preprocessing) {
		case CMP_PREPROCESS_DIFF:
			residual = sample - previous;
			break;
		case CMP_PREPROCESS_MODEL:
			residual = sample - model[i];
			break;
		case CMP_PREPROCESS_NONE:
		case CMP_PREPROCESS_IWT:
		default:
			residual = sample;
			break;
		}

		cmp_encoder_encode(enc, (int16_t)(residual & 0xFFFFU), bs);
		if (cmp_is_error_int(bitstream_error(bs)))
			break;

		if (enc->preprocessing == CMP_PREPROCESS_MODEL)
			model[i] = update_model((uint16_t)sample, model[i], enc->sample_weight,
						values->dtype);

		previous = sample;
	}
}


uint32_t cmp_encode(struct cmp_setup *s, const struct sample_desc *src, void *work_buf,
		    struct bitstream_writer *bs)
{
	struct cmp_encoder enc;
	uint32_t offsets[CMP_GOLOMB_MAX_CODEWORD_BITS];
	struct sample_desc values = *src;
	uint16_t *model = s->preprocessing == CMP_PREPROCESS_MODEL ? work_buf : NULL;
	uint32_t i;
	uint32_t ret;

	ret = cmp_encoder_init(&enc, offsets, s, src->dtype);
	if (cmp_is_error_int(ret))
		return ret;

	/*
	 * Unlike DIFF and MODEL, the IWT needs all samples first. Compute the coefficients
	 * into the work buffer and encode them without further preprocessing.
	 */
	if (s->preprocessing == CMP_PREPROCESS_IWT) {
		iwt_multi_level_i16(src, work_buf);
		values.data = work_buf;
		values.dtype = CMP_I16;
	}

	if (s->encoder_type == CMP_ENCODER_UNCOMPRESSED &&
	    (s->preprocessing == CMP_PREPROCESS_NONE || s->preprocessing == CMP_PREPROCESS_IWT)) {
		write_uncompressed(bs, &values);
		return bitstream_flush(bs);
	}

	i = encode_pairs(&enc, &values, model, bs);
	encode_singles(&enc, &values, model, i, bs);

	return bitstream_flush(bs);
}
