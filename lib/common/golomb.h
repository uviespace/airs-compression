/**
 * @file
 * @author Dominik Loidolt (dominik.loidolt@univie.ac.at)
 * @date   2025
 * @copyright GPL-2.0
 *
 * @brief Common Golomb coding helpers need by compression and decompression
 */

#ifndef CMP_COMMON_GOLOMB_H
#define CMP_COMMON_GOLOMB_H

#include <limits.h>
#include <stdint.h>

#include "../cmp.h"
#include "bithacks.h"
#include "compiler.h"

#define CMP_MAX(a, b) (((a) > (b)) ? (a) : (b))

enum {
	CMP_MIN_GOLOMB_PAR = 1,
	CMP_MAX_GOLOMB_PAR = UINT16_MAX,
	/* The current plan is to only encode uint16_t values. */
	CMP_NUM_BITS_PER_SAMPLE = bitsizeof(uint16_t),
	CMP_GOLOMB_MAX_CODEWORD_BITS = 32
};


/**
 * @brief Finds the first Golomb symbol that exceeds a codeword length limit
 *
 * @param g_par			Golomb parameter from 1 to UINT16_MAX
 * @param max_codeword_bits	codeword length limit
 *
 * @returns the exclusive upper bound on symbols whose codewords fit,
 *	or 0 if no symbol fits
 */

static __inline uint32_t golomb_symbol_limit(uint32_t g_par, unsigned int max_codeword_bits)
{
	uint32_t const cutoff = (2U << ilog2(g_par)) - g_par; /* members in group 0 */
	uint32_t const group_zero_bits = ilog2(g_par) + 1;

	if (max_codeword_bits < group_zero_bits)
		return 0;

	/* Each bit beyond group zero admits another group of g_par symbols. */
	return cutoff + ((max_codeword_bits - group_zero_bits) * g_par);
}


/**
 * @brief Calculates the maximum safe outlier threshold
 *
 * @param g_par		Golomb parameter
 * @param n_bits	number of bits used to represent uncompressed samples
 * @param encoder_type	Golomb encoder type used
 *
 * @returns the largest outlier threshold for which all Golomb codewords emitted
 *	by the selected encoder fit within the maximum codeword length, or 0 on
 *	failure
 */

static __inline uint32_t golomb_upper_bound(uint32_t g_par, enum cmp_encoder_type encoder_type,
					    unsigned int n_bits)
{
	uint32_t limit;

	if (g_par < CMP_MIN_GOLOMB_PAR || g_par > CMP_MAX_GOLOMB_PAR)
		return 0;

	if (n_bits > CMP_NUM_BITS_PER_SAMPLE)
		return 0;

	limit = golomb_symbol_limit(g_par, CMP_GOLOMB_MAX_CODEWORD_BITS);

	/* Reserve space for all used multi-escape symbols. */
	if (encoder_type == CMP_ENCODER_GOLOMB_MULTI) {
		uint32_t const num_escape_symbols = div_round_up_u32(n_bits, 2);

		if (limit <= num_escape_symbols)
			return 0;
		return limit - num_escape_symbols;
	}

	if (encoder_type == CMP_ENCODER_GOLOMB_ZERO)
		return limit - 1;

	return limit;
}


/**
 * @brief Calculate an optimal outlier parameter for zero escape mechanism
 *
 * @param g_par		Golomb parameter
 * @param n_bits	number of bits used to represent uncompressed samples
 *
 * @returns the highest optimal outlier value for a given Golomb parameter, when
 *	the zero escape mechanism is used or 0 on fail
 * @warning Value might be too high to encode with golomb_codeword().
 *
 * @details We are looking for the smallest v such that:
 *   len_escape < len_golomb(v+1)  (1)  // v+1 so zero can be used as escape symbol
 * where
 *   len_escape = ilog2(g_par)+1        // bits for the zero symbol
 *              + n_bits,               // raw value that follows
 * and
 *   len_golomb(x) = group_num(x) + 1   // unary prefix
 *                 + ilog2(g_par)+1    // binary suffix
 * for x >= cutoff.
 *
 * (Note: If x < cutoff, len_golomb(x) = ilog2(g_par)+1. In this scenario,
 * (1) becomes n_bits < 0, which is impossible.  Thus, the crossover point where
 * escape becomes cheaper must occur when v+1 >= cutoff.)
 *
 * (1) simplifies to:
 *   n_bits < group_num(v+1) + 1,
 * -> n_bits =< group_num(v+1).
 *
 * With
 *   group_num(v) = floor((v − cutoff) / g_par),
 * we get
 *   n_bits =< floor((v+1 - cutoff) / g_par)  (2)
 *
 * The lowest v value that satisfies (2) is therefore the last element of
 * group (n_bits-1):
 *    v_low = cutoff + n_bits * g_par - 1
 *
 * That value becomes our outlier threshold – every mapped sample from
 * that value onwards will be encoded via the zero-escape method.
 */

static __inline uint32_t golomb_optimal_outlier_zero(uint32_t g_par, unsigned int n_bits)
{
	uint32_t cutoff;
	uint64_t outlier;

	if (g_par < CMP_MIN_GOLOMB_PAR || g_par > CMP_MAX_GOLOMB_PAR)
		return 0;

	if (n_bits < 1 || n_bits > CMP_GOLOMB_MAX_CODEWORD_BITS)
		return 0;

	/* size of group 0 */
	cutoff = (2U << ilog2(g_par)) - g_par;

	/*
	 * Calculate last member in group (n_bits-1).
	 * Use 64-bit to prevent overflow when g_par is large.
	 */
	outlier = cutoff + ((uint64_t)n_bits * g_par) - 1;

	/*
	 * Cap at UINT32_MAX since we're returning uint32_t and our encoding
	 * functions can't handle larger values anyway.
	 */
	if (outlier > UINT32_MAX)
		return UINT32_MAX;

	return (uint32_t)outlier;
}


/**
 * @brief Calculates the mapped-value limit for writing two Golomb codewords together
 *
 * @param encoder_type	Golomb encoder type used
 * @param g_par		valid Golomb parameter
 * @param outlier	first mapped value that uses an escape
 *
 * @returns the exclusive limit for mapped values that need no escape and
 *	produce codewords of at most 16 bits, or 0 if no value qualifies
 */

static __inline uint32_t golomb_pair_limit(enum cmp_encoder_type encoder_type, uint32_t g_par,
					   uint32_t outlier)
{
	/* The first symbol that needs more than half of a 32-bit write. */
	uint32_t short_limit = golomb_symbol_limit(g_par, 16);

	if (encoder_type == CMP_ENCODER_GOLOMB_ZERO)
		short_limit--;

	return min_u32(outlier, short_limit);
}

#endif /* CMP_COMMON_GOLOMB_H */
