/**
 * @file
 * @author Dominik Loidolt (dominik.loidolt@univie.ac.at)
 * @date   2025
 * @copyright GPL-2.0
 *
 * @brief Integer wavelet transform (IWT)
 */

#include <stdint.h>
#include <stddef.h>

#include "iwt.h"
#include "../cmp.h"
#include "../common/sample_reader.h"
#include "../common/compiler.h"
#include "../common/bithacks.h"


/* ====== Helper Functions for Integer Wavelet Transform (IWT) ===== */
/**
 * @brief Calculates the odd detail (high frequency) transform coefficient of the IWT
 *
 * @param centre	centre value of the kernel
 * @param left		left neighbour value
 * @param right		right neighbour value
 *
 * @returns the odd detail (high frequency) coefficient
 */

static __inline int16_t iwt_odd_coefficient(int16_t centre, int16_t left, int16_t right)
{
	return (int16_t)(centre - floor_division_by_2(left + right));
}

/**
 * @brief Calculates the last odd detail (high frequency) transform coefficient of the IWT
 *
 * @param centre	centre value of the kernel
 * @param left		left neighbour value
 *
 * @returns the last odd detail (high frequency) coefficient
 */

static __inline int16_t iwt_last_odd_coefficient(int16_t centre, int16_t left)
{
	return (int16_t)(centre - left);
}


/**
 * @brief Calculates the even approximation (low frequency) transform coefficient of the IWT
 *
 * @param centre		centre value of the kernel
 * @param odd_coef_left		left neighbour odd detail (high frequency) coefficient
 * @param odd_coef_right	right neighbour odd detail (high frequency) coefficient
 *
 * @returns the even approximation (low frequency) coefficient
 */

static __inline int16_t iwt_even_coefficient(int16_t centre, int16_t odd_coef_left,
					     int16_t odd_coef_right)
{
	return (int16_t)(centre + floor_division_by_4(odd_coef_left + odd_coef_right));
}


/**
 * @brief Calculates an edge even approximation (low frequency) transform coefficient of the IWT
 *
 * @param centre		centre value of the kernel
 * @param odd_coef_neighbour	neighbouring odd detail (high frequency) coefficient
 *
 * @returns the calculated edge even approximation (low frequency) coefficient
 */

static __inline int16_t iwt_edge_even_coefficient(int16_t centre, int16_t odd_coef_neighbour)
{
	return (int16_t)(centre + floor_division_by_2(odd_coef_neighbour));
}


/**
 * @brief Perform single level integer wavelet transform (IWT)
 *
 * @param x	pointer to the sample descriptor of the input data
 * @param y	pointer to the output coefficients buffer (can be the same as
 *		x->data for in-place calculation if x->dtype is CMP_I16)
 * @param s	stride; spacing between elements processed; must be > 0
 *		(starts at 1, doubles each level in multi-level decomposition)
 *
 * @see implementation is based on equation (5.24) from
 *	D. Solomon, Data Compression, 4th ed, 2007, Springer, pp. 608-610
 *
 * Coefficient Arrangement:
 * - detail (high frequency) coefficients are stored on odd indexes
 * - approximation (low frequency) coefficients are stored on even indexes
 */

static ALWAYS_INLINE void iwt_level(const struct sample_desc *x, int16_t *y, uint32_t s)
{
	uint32_t const n = x->num_samples;
	const uint8_t *group; /* RAW12: the 3 bytes that hold x[i] and x[i + 1] */
	uint32_t i;
	/*
	 * We use int32_t on purpose, even though the values fit in int16_t.
	 * With int16_t the compiler converts them to 32 bits again on every
	 * use, which made the IWT 2% to 4% slower on the GR712RC.
	 */
	int32_t even_sample_left, odd_sample, even_sample_right; /* x[i], x[i + s], x[i + 2 * s] */
	int32_t odd_coef_left, odd_coef_right;                   /* y[i - s], y[i + s] */

	if (n == 0)
		return;

	/* Only one element: the output equals the input */
	if (s >= n) {
		y[0] = sample_read_i16(x, 0);
		return;
	}

	/* Two elements to process, handle as a special case */
	if (2 * s >= n) {
		y[s] = iwt_last_odd_coefficient(sample_read_i16(x, s), sample_read_i16(x, 0));
		y[0] = iwt_edge_even_coefficient(sample_read_i16(x, 0), y[s]);
		return;
	}

	/* Compute the first two coefficients outside the loop for performance */
	odd_coef_left = iwt_odd_coefficient(sample_read_i16(x, s), sample_read_i16(x, 0),
					    sample_read_i16(x, 2 * s));
	y[s] = (int16_t)odd_coef_left;
	y[0] = iwt_edge_even_coefficient(sample_read_i16(x, 0), (int16_t)odd_coef_left);

	/* Process the coefficients in the middle */
	even_sample_left = sample_read_i16(x, 2 * s);
	group = (const uint8_t *)x->data + 3; /* skip x[0] and x[1] */
	for (i = 2 * s; i < n - (2 * s); i += 2 * s) {
		if (x->dtype == CMP_RAW12 && s == 1) {
			/*
			 * As i is even, x[i + 1] is always the second sample of its group and
			 * x[i + 2] the first one of the next group. sample_read_i16() would
			 * calculate the position from the index for every sample.
			 */
			odd_sample = (group[1] >> 4) | (group[2] << 4);
			even_sample_right = group[3] | ((group[4] & 0xF) << 8);
			group += 3;
		} else {
			odd_sample = sample_read_i16(x, i + s);
			even_sample_right = sample_read_i16(x, i + (2 * s));
		}
		odd_coef_right = iwt_odd_coefficient((int16_t)odd_sample, (int16_t)even_sample_left,
						     (int16_t)even_sample_right);

		y[i + s] = (int16_t)odd_coef_right;
		y[i] = iwt_even_coefficient((int16_t)even_sample_left, (int16_t)odd_coef_left,
					    (int16_t)odd_coef_right);

		odd_coef_left = odd_coef_right;
		even_sample_left = even_sample_right;
	}

	/* Compute the last coefficient(s) outside the loop for performance */
	if (i < n - s) { /* two elements over? */
		odd_coef_right = iwt_last_odd_coefficient(sample_read_i16(x, i + s),
							  (int16_t)even_sample_left);
		y[i + s] = (int16_t)odd_coef_right;
		y[i] = iwt_even_coefficient((int16_t)even_sample_left, (int16_t)odd_coef_left,
					    (int16_t)odd_coef_right);
	} else {
		y[i] = iwt_edge_even_coefficient((int16_t)even_sample_left, (int16_t)odd_coef_left);
	}
}


/*
 * One level of contiguous int16_t samples: the first level of I16 and U16
 * data, and all later levels
 */
static void iwt_single_level_i16(const int16_t *x, int16_t *y, uint32_t n, uint32_t s)
{
	struct sample_desc in;

	in.data = x;
	in.num_samples = n;
	in.dtype = CMP_I16;
	iwt_level(&in, y, s);
}


/* The first level of I16-in-I32 data, read from the source */
static void iwt_first_level_i16_in_i32(const struct sample_desc *src, int16_t *y)
{
	struct sample_desc in = *src;

	in.dtype = CMP_I16_IN_I32; /* the same data type, but now a constant */
	iwt_level(&in, y, 1);
}


/* The first level of RAW12 data, read from the source */
static void iwt_first_level_raw12(const struct sample_desc *src, int16_t *y)
{
	struct sample_desc in = *src;

	in.dtype = CMP_RAW12; /* the same data type, but now a constant */
	iwt_level(&in, y, 1);
}


void iwt_multi_level_i16(const struct sample_desc *src_desc, int16_t *output)
{
	uint32_t const num_samples = src_desc->num_samples;
	uint32_t stride;

	/*
	 * The first level reads the samples in the data type of the source and
	 * writes the coefficients to the output as int16_t.
	 */
	switch (src_desc->dtype) {
	case CMP_I16_IN_I32:
		iwt_first_level_i16_in_i32(src_desc, output);
		break;
	case CMP_RAW12:
		iwt_first_level_raw12(src_desc, output);
		break;
	case CMP_I16:
	case CMP_U16:
	default:
		iwt_single_level_i16(src_desc->data, output, num_samples, 1);
		break;
	}

	/* All other levels work in place on the int16_t values in the output. */
	for (stride = 2; stride < num_samples; stride <<= 1)
		iwt_single_level_i16(output, output, num_samples, stride);
}
