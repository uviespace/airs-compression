/**
 * @file
 * @author Dominik Loidolt (dominik.loidolt@univie.ac.at)
 * @date   2025
 * @copyright GPL-2.0
 *
 * @brief Data Compression Encoder Implementation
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
	enum cmp_encoder_type encoder_type;   /* Algorithm used for encoding samples */
	uint32_t g_par;                       /* Golomb parameter */
	uint32_t g_par_log2;                  /* Precomputed log2(g_par) for performance */
	uint32_t outlier;                     /* Threshold value for encoding outliers */
	uint32_t n_bits;                      /* Number of bits to encode */
	enum cmp_preprocessing preprocessing; /* Preprocessing method */
	uint32_t recip;                       /* Multiplier used instead of dividing by g_par */
	uint32_t pair_limit;                  /* Smaller values have codewords of <= 16 bits */
	uint32_t model_rate;                  /* Model adaptation rate (MODEL) */
};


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


static uint32_t cmp_encoder_init(struct cmp_encoder *enc, struct cmp_setup *s, enum cmp_type dtype)
{
	if (!enc)
		return CMP_ERROR(INT_ENCODER);
	memset(enc, 0, sizeof(*enc));

	if (!s)
		return CMP_ERROR(INT_ENCODER);

	enc->encoder_type = s->encoder_type;
	enc->n_bits = encoder_value_bits(s, dtype);
	enc->preprocessing = s->preprocessing;
	enc->model_rate = s->model_rate;

	switch (enc->encoder_type) {
	case CMP_ENCODER_UNCOMPRESSED:
		break;

	case CMP_ENCODER_GOLOMB_ZERO:
	case CMP_ENCODER_GOLOMB_MULTI:
		if (s->encoder_param < CMP_MIN_GOLOMB_PAR || s->encoder_param > CMP_MAX_GOLOMB_PAR)
			return CMP_ERROR(PARAMS_INVALID);
		enc->g_par = s->encoder_param;
		enc->g_par_log2 = ilog2(enc->g_par);
		enc->recip = UINT32_MAX / enc->g_par + 1;

		if (enc->encoder_type == CMP_ENCODER_GOLOMB_ZERO)
			enc->outlier = golomb_optimal_outlier_zero(enc->g_par, enc->n_bits);
		else
			enc->outlier = s->outlier;

		/* ensure we do not Golomb-encode too large values */
		enc->outlier =
			min_u32(enc->outlier,
				golomb_upper_bound(enc->g_par, enc->encoder_type, enc->n_bits));
		if (enc->outlier == 0)
			return CMP_ERROR(PARAMS_INVALID);

		enc->pair_limit = golomb_pair_limit(enc->encoder_type, enc->g_par, enc->outlier);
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
	struct cmp_setup setup = { 0 };

	setup.preprocessing = CMP_PREPROCESS_NONE;
	setup.encoder_type = encoder_type;
	setup.encoder_param = encoder_param;
	setup.outlier = outlier;
	return cmp_encoder_init(&enc_dummy, &setup, CMP_I16);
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


/**
 * @brief Forms a codeword according to the Golomb code
 *
 * @param enc		initialised Golomb encoder
 * @param value		value to be encoded, must be smaller than
 *			golomb_upper_bound()
 * @param rice		non-zero if the Golomb parameter is a power of two
 * @param cw		pointer where the codeword is stored
 *
 * @returns the length of the codeword in bits
 */

static __inline unsigned int golomb_codeword(const struct cmp_encoder *enc, uint32_t value,
					     int rice, uint32_t *cw)
{
	uint32_t const cutoff = (2U << enc->g_par_log2) - enc->g_par; /* members in group 0 */

	if (rice) {
		uint32_t const quotient = value >> enc->g_par_log2;
		uint32_t const remainder = value & (enc->g_par - 1);
		uint32_t const rice_base = enc->g_par << 1;
		uint32_t const prefix = (rice_base << quotient) - rice_base;

		*cw = prefix | remainder;
		return quotient + enc->g_par_log2 + 1;
	}
	if (value < cutoff) { /* group 0 */
		*cw = value;
		return enc->g_par_log2 + 1;
	} else { /* other groups */
		uint32_t const reg_mask = bitsizeof(value) - 1;
		/*
		 * Instead of dividing the offset (value - cutoff) by g_par,
		 * multiply it by the precomputed reciprocal. The reciprocal is
		 * scaled by 2^32, so take the high 32 bits of the product. On
		 * the GR712RC, the multiply leaves those bits in the Y register.
		 */
		uint32_t const group_num =
			(uint32_t)(((uint64_t)(value - cutoff) * enc->recip) >> 32);
		uint32_t const remainder = value - cutoff - (group_num * enc->g_par);
		uint32_t const unary_code = (1U << (group_num & reg_mask)) - 1;
		uint32_t const base_codeword = cutoff << 1;
		uint32_t len = enc->g_par_log2 + 1;
		uint32_t codeword = unary_code << ((len + 1) & reg_mask);

		codeword += base_codeword + remainder;
		len += 1 + group_num; /* length of the codeword */

		*cw = codeword;
		return len;
	}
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
 */
static ALWAYS_INLINE uint32_t encode_pairs_loop(enum cmp_encoder_type encoder_type, int rice,
						const struct cmp_encoder *enc,
						const struct sample_desc *values, uint16_t *model,
						struct bitstream_writer *bs)
{
	enum {
		BLOCK_VALUES = 64,
		/* Worst case of a block: every value written as the longest escape */
		BLOCK_MAX_BITS = BLOCK_VALUES * CMP_MAX_BITS_PER_SAMPLE
	};

	unsigned int const n_bits = values->dtype == CMP_RAW12 ? 12 : 16;

	/* A local copy of the writer stays in registers. */
	struct bitstream_writer writer = *bs;
	const uint8_t *src = values->data;

	uint32_t last = 0; /* DIFF starts with a predictor of zero. */
	uint32_t i = 0;

	while (values->num_samples - i >= BLOCK_VALUES &&
	       bitstream_can_add_unchecked(&writer, BLOCK_MAX_BITS)) {
		uint32_t j;

		for (j = 0; j < BLOCK_VALUES; j += 2) {
			uint32_t a, b, x, y;

			src += sample_read_pair(src, values->dtype, &a, &b);
			switch (enc->preprocessing) {
			case CMP_PREPROCESS_DIFF:
				x = a - last;
				y = b - a;
				last = b;
				break;
			case CMP_PREPROCESS_MODEL:
				x = a - model[0];
				y = b - model[1];
				model[0] = (uint16_t)update_model((int16_t)a, (int16_t)model[0],
								  (int)enc->model_rate,
								  values->dtype);
				model[1] = (uint16_t)update_model((int16_t)b, (int16_t)model[1],
								  (int)enc->model_rate,
								  values->dtype);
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
			encode_mapped_pair(enc, x, y, encoder_type, rice, &writer);
		}
		i += BLOCK_VALUES;
	}
	*bs = writer;
	return i;
}


static uint32_t encode_pairs(const struct cmp_encoder *enc, const struct sample_desc *values,
			     uint16_t *model, struct bitstream_writer *bs)
{
	if (enc->encoder_type == CMP_ENCODER_UNCOMPRESSED)
		return 0;

	/* Select the Rice loop once before reading the pairs. */
	if (is_power_of_two(enc->g_par))
		return encode_pairs_loop(enc->encoder_type, 1, enc, values, model, bs);

	return encode_pairs_loop(enc->encoder_type, 0, enc, values, model, bs);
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
			model[i] = (uint16_t)update_model((int16_t)sample, (int16_t)model[i],
							  (int)enc->model_rate, values->dtype);

		previous = sample;
	}
}


uint32_t cmp_encode(struct cmp_setup *s, const struct sample_desc *src, void *work_buf,
		    struct bitstream_writer *bs)
{
	struct cmp_encoder enc;
	struct sample_desc values = *src;
	uint16_t *model = s->preprocessing == CMP_PREPROCESS_MODEL ? work_buf : NULL;
	uint32_t i;
	uint32_t ret;

	ret = cmp_encoder_init(&enc, s, src->dtype);
	if (cmp_is_error_int(ret))
		return ret;

	if (s->preprocessing == CMP_PREPROCESS_NONE &&
	    s->encoder_type == CMP_ENCODER_UNCOMPRESSED) {
		write_uncompressed(bs, src);
		return bitstream_flush(bs);
	}

	/*
	 * Unlike DIFF and MODEL, the IWT needs all samples first. Compute the coefficients
	 * into the work buffer and encode them without further preprocessing.
	 */
	if (s->preprocessing == CMP_PREPROCESS_IWT) {
		iwt_multi_level_i16(src, work_buf);
		values.data = work_buf;
		values.dtype = CMP_I16;
	}

	i = encode_pairs(&enc, &values, model, bs);
	encode_singles(&enc, &values, model, i, bs);

	return bitstream_flush(bs);
}
