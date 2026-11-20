#pragma once
#include "qupathxx/expression_matrix.hpp"
#include <functional>

namespace qpx {
class ExpressionMatrixSpatialSnapshot;
namespace detail {
std::size_t backup_expression_matrix(
    const ExpressionMatrixSource&,const std::string& output,const std::atomic<bool>* cancelled,
    const std::function<void()>& protect_output);
std::size_t export_expression_matrix_csv(
    const ExpressionMatrixSource&, const std::string& output,
    const std::vector<std::string>& features, const std::atomic<bool>* cancelled,
    const std::function<void()>& protect_output);
std::size_t export_expression_matrix_positions(
    const ExpressionMatrixSource&, const std::string& output, const std::atomic<bool>* cancelled,
    const std::function<void()>& protect_output);
std::size_t export_expression_matrix_positions(
    const ExpressionMatrixSpatialSnapshot&, const std::string& output, const std::atomic<bool>* cancelled,
    const std::function<void()>& protect_output);
std::size_t export_expression_matrix_market(
    const ExpressionMatrixSource&, const std::string& output, const std::atomic<bool>* cancelled,
    const std::function<void()>& protect_output,bool real=false);
struct ExportedMatrix {
    std::size_t bytes;
    std::string implementation_sha256;
};
ExportedMatrix export_expression_matrix_plugin(
    const ExpressionMatrixSource&, const std::string& provider_id, const std::string& output,
    const std::atomic<bool>* cancelled, const std::function<void()>& protect_output);
}
}
