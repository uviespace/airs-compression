/**
 * @file
 * @author Dominik Loidolt (dominik.loidolt@univie.ac.at)
 * @date   2025
 * @copyright GPL-2.0
 *
 * @brief Data preprocessing implementation for compression
 *
 * This file contains functions for various data preprocessing methods
 * used in a compression algorithm.
 * It uses an array of preprocessing_method structures to organize different
 * preprocessing techniques. Each structure includes function pointers for
 * calculating work buffer size, initialise the processing, and processing the
 * data.
 *
 */

#include <stdint.h>
#include <stddef.h>

#include "preprocess.h"
#include "iwt.h"
#include "../cmp.h"
#include "../common/sample_reader.h"
#include "../common/compiler.h"
#include "../common/bithacks.h"
#include "../common/err_private.h"
#include "../common/common_preprocess.h"


/* ====== Preprocessing Method Functions ====== */
/**
 * @brief Calculates the required work buffer size for none preprocessing
 *
 * @param input_size	unused
 *
 * @returns 0
 */

static uint32_t none_get_work_buf_size(uint32_t input_size UNUSED)
{
	return 0;
}


/**
 * @brief Initialise none preprocessing
 *
 * @param src_desc	source data descriptor pointer
 * @param work_buf	unused
 * @param work_buf_size	unused
 *
 * @returns returns the number of elements to preprocess or an error, which can
 *	be checked with cmp_is_error()
 */

static uint32_t none_init(const struct sample_desc *src_desc, void *work_buf UNUSED,
			  uint32_t work_buf_size UNUSED)
{
	return src_desc->num_samples;
}


/**
 * @brief Processes data with none preprocessing
 *
 * @param i		index of the data
 * @param src_desc	source data descriptor pointer
 *
 * @param work_buf	unused
 *
 * @returns the processed data at index i
 */

static int16_t none_process(uint32_t i, const struct sample_desc *src_desc, void *work_buf UNUSED)
{
	return sample_read_i16(src_desc, i);
}


/**
 * @brief Processes data using 1d difference preprocessing
 *
 * @param i		index of the data
 * @param src_desc	source data descriptor pointer
 * @param work_buf	unused
 *
 * @returns the processed data at index i
 */

static int16_t diff_process(uint32_t i, const struct sample_desc *src_desc, void *work_buf UNUSED)
{
	if (i == 0)
		return sample_read_i16(src_desc, i);

	return (int16_t)(sample_read_i16(src_desc, i) - sample_read_i16(src_desc, i - 1));
}


/**
 * @brief Calculates the required work buffer size for IWT preprocessing
 *
 * @param num_samples	number of data samples to perform the IWT on
 *
 * @returns the minimum required work buffer size
 */

static uint32_t iwt_get_work_buf_size(uint32_t num_samples)
{
	return num_samples * sizeof(int16_t);
}


/**
 * @brief Initialise multi level IWT preprocessing
 *
 * This function pre-calculates the IWT coefficient and put them in the working
 * buffer
 *
 * @param src_desc	source data descriptor pointer
 * @param work_buf	pointer to the working buffer for temporary results
 * @param work_buf_size	size in bytes of the working buffer
 *
 * @returns the number of samples to process or an error code is returned (which
 *	can be checked using cmp_is_error()).
 */

static uint32_t iwt_init(const struct sample_desc *src_desc, void *work_buf, uint32_t work_buf_size)
{
	int16_t *pre_cal_coefficient = (int16_t *)work_buf;

	if (!work_buf)
		return CMP_ERROR(WORK_BUF_NULL);
	if (work_buf_size < iwt_get_work_buf_size(src_desc->num_samples))
		return CMP_ERROR(WORK_BUF_TOO_SMALL);
	if (!is_aligned(work_buf, sizeof(*pre_cal_coefficient)))
		return CMP_ERROR(WORK_BUF_UNALIGNED);

	iwt_multi_level_i16(src_desc, pre_cal_coefficient);

	return src_desc->num_samples;
}


/**
 * @brief Processes data using multi level IWT preprocessing
 *
 * @param i		index of the data
 * @param src_desc	unused (IWT coefficients are pre-calculated in work_buf)
 * @param work_buf	pointer to the working buffer
 *
 * @returns the processed data at index i
 */

static int16_t iwt_process(uint32_t i, const struct sample_desc *src_desc UNUSED, void *work_buf)
{
	int16_t *pre_cal_coefficient = work_buf;

	return pre_cal_coefficient[i];
}


/**
 * @brief Initialise model preprocessing
 *
 * @param src_desc	source data descriptor pointer
 * @param work_buf	pointer to the buffer where the model to be subtracted
 *			from data is stored
 * @param work_buf_size	size in bytes of the working buffer
 *
 * @returns the number of samples to process or an error code is returned (which
 *	can be checked using cmp_is_error()).
 */

static uint32_t model_init(const struct sample_desc *src_desc, void *work_buf,
			   uint32_t work_buf_size)
{
	if (!work_buf)
		return CMP_ERROR(WORK_BUF_NULL);
	if (work_buf_size < model_buffer_size(src_desc->num_samples))
		return CMP_ERROR(WORK_BUF_TOO_SMALL);
	if (!is_aligned(work_buf, sizeof(uint16_t)))
		return CMP_ERROR(WORK_BUF_UNALIGNED);

	return src_desc->num_samples;
}


/**
 * @brief Processes data using model preprocessing
 *
 * @param i		index of the data
 * @param src_desc	source data descriptor pointer
 * @param work_buf	pointer to the working buffer containing the model
 *
 * @returns the processed data for the i-th data sample
 */

static int16_t model_process(uint32_t i, const struct sample_desc *src_desc, void *work_buf)
{
	const uint16_t *model = work_buf;

	return (int16_t)(sample_read_i16(src_desc, i) - model[i]);
}


/* ====== Public API ====== */
const struct preprocessing_method *preprocessing_get_method(enum cmp_preprocessing type)
{
	static const struct preprocessing_method preprocessing_methods[] = {
		{ CMP_PREPROCESS_NONE,  none_get_work_buf_size, none_init,  none_process  },
		{ CMP_PREPROCESS_DIFF,  none_get_work_buf_size, none_init,  diff_process  },
		{ CMP_PREPROCESS_IWT,   iwt_get_work_buf_size,  iwt_init,   iwt_process   },
		{ CMP_PREPROCESS_MODEL, model_buffer_size,      model_init, model_process }
	};
	size_t i;

	for (i = 0; i < ARRAY_SIZE(preprocessing_methods); i++) {
		if (preprocessing_methods[i].type == type)
			return &preprocessing_methods[i];
	}
	return NULL;
}
