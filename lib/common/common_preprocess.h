/**
 * @file
 * @author Dominik Loidolt (dominik.loidolt@univie.ac.at)
 * @date   2025
 * @copyright GPL-2.0
 *
 * @brief Common parts of the preprocessing used for compression and decompression
 */

#ifndef CMP_COMMON_PREPROCESSING_H
#define CMP_COMMON_PREPROCESSING_H

#include <stdint.h>
#include <string.h>

#include "../cmp.h"
#include "bithacks.h"
#include "compiler.h"
#include "sample_reader.h"


/** Maximum allowed model adaptation rate parameter  */
enum { CMP_MAX_MODEL_RATE = 16 };


/**
 * @brief Returns the number of significant bits produced by preprocessing
 *
 * @param type		preprocessing method
 * @param dtype		sample data type
 *
 * @returns the number of bits required by the preprocessed values
 */
static __inline unsigned int preprocessing_get_output_bits(enum cmp_preprocessing type,
							   enum cmp_type dtype)
{
	switch (type) {
	case CMP_PREPROCESS_IWT:
		/* The 16-bit IWT can expand 12-bit input up to 16-bit coefficients. */
		return bitsizeof(int16_t);
	case CMP_PREPROCESS_NONE:
	case CMP_PREPROCESS_DIFF:
	case CMP_PREPROCESS_MODEL:
	default:
		/*
		 * DIFF and MODEL residuals wrap at the source bit depth. For a
		 * 12-bit sample, a difference of 4095 is the same as -1, so the
		 * residual fits in 12 bits rather than requiring an extra bit.
		 */
		if (dtype == CMP_RAW12)
			return 12;
		else
			return bitsizeof(int16_t);
	}
}


/**
 * @brief Calculates the number of bytes required for a model buffer.
 *
 * @param num_samples	number of samples requiring a model state
 * @returns required model buffer size in bytes
 */
static __inline uint32_t model_buffer_size(uint32_t num_samples)
{
	/* Store one 16-bit value per sample for every input format. */
	return num_samples * sizeof(int16_t);
}


/**
 * @brief Initialises the model with the samples that start a model sequence
 *
 * @param model		model buffer of at least model_buffer_size() bytes
 * @param src_desc	samples that become the model
 */
static __inline void model_init(uint16_t *model, const struct sample_desc *src_desc)
{
	uint32_t i;

	switch (src_desc->dtype) {
	case CMP_I16:
	case CMP_U16:
		memcpy(model, src_desc->data, get_packed_size(src_desc));
		break;
	case CMP_I16_IN_I32:
	case CMP_RAW12:
	default:
		for (i = 0; i < src_desc->num_samples; i++)
			model[i] = sample_read_u16(src_desc, i);
		break;
	}
}


static __inline enum cmp_type get_state_sample_type(enum cmp_type state_type)
{
	switch (state_type) {
	case CMP_U16:
	case CMP_RAW12:
		return CMP_U16;
	case CMP_I16:
	case CMP_I16_IN_I32:
	default:
		return CMP_I16;
	}
}


/**
 * @brief Calculate updated model
 *
 * @param sample	sample (16-bit pattern of signed or unsigned samples)
 * @param model		model value (16-bit pattern)
 * @param sample_weight	CMP_MAX_MODEL_RATE - model_rate, the weight of the
 *			sample in sixteenths
 * @param dtype		type of the samples
 *
 * @returns the updated model value
 */

static __inline uint16_t update_model(uint16_t sample, uint16_t model, uint32_t sample_weight,
				      enum cmp_type dtype)
{
	enum { MODEL_SHIFT_BITS = 4 };
	compile_time_assert(CMP_MAX_MODEL_RATE == 1 << MODEL_SHIFT_BITS, model_rate_shift_mismatch);
	compile_time_assert((-1 >> 1) == -1, arithmetic_shift_needed);
	uint32_t sign_bit_mask = 0;
	int32_t delta;

	/*
	 * The XORs flip the sign bit of signed samples, which adds 32768 and maps
	 * them in order onto 0..65535. The difference then needs no type-specific
	 * cast. A 16-bit difference alone could not tell -2 from +65534.
	 */
	if (dtype == CMP_I16 || dtype == CMP_I16_IN_I32)
		sign_bit_mask = 0x8000;
	delta = (int32_t)(sample ^ sign_bit_mask) - (int32_t)(model ^ sign_bit_mask);

	/*
	 * We can rearrange the formula to get rid of one multiplication:
	 *
	 *   (model * rate + data * (16 - rate)) >> 4
	 * = (model * (16 - w) + data * w) >> 4            substitute w = 16 - rate
	 * = (model * 16 - model * w + data * w) >> 4      multiply out model * (16 - w)
	 * = (16 * model + data * w - model * w) >> 4      reorder the terms
	 * = (16 * model + (data - model) * w) >> 4        factor out w
	 * = model + (((data - model) * w) >> 4)           move 16 * model out of the shift
	 */
	return (uint16_t)(model + (uint32_t)((delta * (int32_t)sample_weight) >> MODEL_SHIFT_BITS));
}

#endif /* CMP_COMMON_PREPROCESSING_H */
