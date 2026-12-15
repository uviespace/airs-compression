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


/* ====== Integer Wavelet Transform (IWT) Processing ====== */
/**
 * @brief Perform single level integer wavelet transform (IWT) for int16_t data
 *
 * @param x	pointer to the input data
 * @param y	pointer to the output coefficients buffer (can be the same as x
 *		for in-place calculation)
 * @param n	total number of int16_t samples in input and output buffer
 * @param s	stride; spacing between elements processed; must be > 0
 *		(starts at 1, doubles each level in multi-level decomposition)
 *
 * @see implementation is based on equation (5.24) from
 *	D. Solomon, Data Compression, 4th ed, 2007, Springer, pp. 608-610
 *
 * Coefficient Arrangement:
 * - detail (high frequency) coefficients are stored on odd indexes
 * - approximation (low frequency) coefficients are stored on even indexes
 *
 */

static void iwt_single_level_i16(const int16_t *x, int16_t *y, size_t n, size_t s)
{
	size_t i;
	/*
	 * We use int32_t on purpose, even though the values fit in int16_t.
	 * With int16_t the compiler converts them to 32 bits again on every
	 * use, which made the IWT 2% to 4% slower on the GR712RC.
	 */
	int32_t even_sample_left, even_sample_right; /* x[i], x[i + 2 * s] */
	int32_t odd_coef_left, odd_coef_right;       /* y[i - s], y[i + s] */

	if (n == 0)
		return;

	/* Only one element: the output equals the input */
	if (s >= n) {
		y[0] = x[0];
		return;
	}

	/* Two elements to process, handle as a special case */
	if (2 * s >= n) {
		y[s] = iwt_last_odd_coefficient(x[s], x[0]);
		y[0] = iwt_edge_even_coefficient(x[0], y[s]);
		return;
	}

	/* Compute the first two coefficients outside the loop for performance */
	odd_coef_left = iwt_odd_coefficient(x[s], x[0], x[2 * s]);
	y[s] = (int16_t)odd_coef_left;
	y[0] = iwt_edge_even_coefficient(x[0], (int16_t)odd_coef_left);

	/* Process the coefficients in the middle */
	even_sample_left = x[2 * s];
	for (i = 2 * s; i < n - (2 * s); i += 2 * s) {
		even_sample_right = x[i + (2 * s)];
		odd_coef_right = iwt_odd_coefficient(x[i + s], (int16_t)even_sample_left,
						     (int16_t)even_sample_right);

		y[i + s] = (int16_t)odd_coef_right;
		y[i] = iwt_even_coefficient((int16_t)even_sample_left, (int16_t)odd_coef_left,
					    (int16_t)odd_coef_right);

		odd_coef_left = odd_coef_right;
		even_sample_left = even_sample_right;
	}

	/* Compute the last coefficient(s) outside the loop for performance */
	if (i < n - s) { /* two elements over? */
		odd_coef_right = iwt_last_odd_coefficient(x[i + s], (int16_t)even_sample_left);
		y[i + s] = (int16_t)odd_coef_right;
		y[i] = iwt_even_coefficient((int16_t)even_sample_left, (int16_t)odd_coef_left,
					    (int16_t)odd_coef_right);
	} else {
		y[i] = iwt_edge_even_coefficient((int16_t)even_sample_left, (int16_t)odd_coef_left);
	}
}


void iwt_multi_level_i16(const struct sample_desc *src_desc, int16_t *output)
{
	size_t const num_samples = src_desc->num_samples;
	const int16_t *input;
	size_t stride;
	uint32_t i;

	if (num_samples == 1) {
		output[0] = sample_read_i16(src_desc, 0);
		return;
	}

	switch (src_desc->dtype) {
	case CMP_I16:
	case CMP_U16:
		input = src_desc->data;
		break;
	case CMP_I16_IN_I32:
	case CMP_RAW12:
	default:
		/*
		 * For non-contiguous 16-bit samples, extract them into a
		 * contiguous array before applying the transform.
		 */
		for (i = 0; i < num_samples; i++)
			output[i] = sample_read_i16(src_desc, i);
		input = output;
		break;
	}


	for (stride = 1; stride < num_samples; stride <<= 1) {
		iwt_single_level_i16(input, output, num_samples, stride);
		input = output;
	}
}
