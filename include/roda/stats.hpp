/**
 * @file stats.hpp
 * @brief Resumo estatístico de uma série de medidas (tempos de benchmark, latências de tarefa).
 * @details Regra do plano (seção 6): uma medida só não prova nada; todo número de desempenho
 * sai com a quantidade de repetições e a variabilidade. Este resumo é o formato comum.
 */
#pragma once

#include <cstddef>
#include <span>

namespace roda {

/** @brief Resumo de uma série. Com `n == 0`, todos os campos são 0. */
struct Summary {
    std::size_t n = 0;   /**< Quantidade de medidas. */
    double mean = 0.0;   /**< Média aritmética. */
    double stddev = 0.0; /**< Desvio padrão amostral (divide por n - 1); 0 com uma medida só. */
    double min = 0.0;    /**< Menor medida. */
    double max = 0.0;    /**< Maior medida. */
    double median = 0.0; /**< Mediana (média das duas do meio quando n é par); menos sensível a picos que a média. */
    double cv = 0.0;     /**< Coeficiente de variação, stddev / mean (0 a ∞); 0 se a média é 0. */
};

/**
 * @brief Resume uma série.
 * @param values As medidas, em qualquer ordem e unidade (a do resumo é a mesma). NaN é ignorado.
 * @return O resumo; série vazia (ou só de NaN) dá tudo 0.
 */
Summary summarize(std::span<const double> values);

} // namespace roda
