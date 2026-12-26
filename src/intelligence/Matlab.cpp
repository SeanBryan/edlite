// SPDX-License-Identifier: GPL-3.0-only

#include "../LanguageIntelligence.h"

#include <algorithm>

namespace edlite {
namespace {

// A quote after an expression is transpose. Whitespace distinguishes forms
// such as [x 'label'] and disp 'label'.
bool IsTranspose(std::string_view source, std::size_t position)
{
    if (position == 0)
        return false;
    const char previous = source[position - 1];
    return IsAsciiIdentifier(previous) || previous == ')' || previous == ']' ||
           previous == '}' || previous == '\'' || previous == '"' || previous == '.';
}

bool IsBlockMarker(std::string_view source, std::size_t position)
{
    std::size_t start = position;
    while (start > 0 && IsHorizontalSpace(source[start - 1]))
        --start;
    if (start > 0 && !IsLineBreak(source[start - 1]))
        return false;
    const auto rest = source.substr(position + 2, EndOfLine(source, position) - position - 2);
    return std::all_of(rest.begin(), rest.end(), IsHorizontalSpace);
}

std::size_t SkipBlock(std::string_view source, std::size_t position)
{
    const char marker = source[position];
    position = EndOfLine(source, position);
    int depth = 1;
    while (position < source.size()) {
        ++position;
        while (position < source.size() && IsHorizontalSpace(source[position]))
            ++position;
        if (position + 1 < source.size() && source[position] == marker &&
            IsBlockMarker(source, position)) {
            if (source[position + 1] == '{')
                ++depth;
            if (source[position + 1] == '}' && --depth == 0)
                break;
        }
        position = EndOfLine(source, position);
    }
    return EndOfLine(source, position);
}

std::size_t SkipText(std::string_view source, std::size_t position)
{
    const char ch = source[position];
    if (ch == '%' || ch == '#')
        return source.compare(position + 1, 1, "{") == 0 && IsBlockMarker(source, position)
            ? SkipBlock(source, position) : EndOfLine(source, position);
    if (source.compare(position, 3, "...") == 0)
        return EndOfLine(source, position);
    if (ch == '"' || (ch == '\'' && !IsTranspose(source, position)))
        return SkipQuotedText(source, position, ch == '"');
    return position;
}

constexpr LocalSymbols symbols{
    &Settings::matlabRoots, false,
    [](std::string_view ext) {
        return ext == ".m" || ext == ".mlx" || ext == ".p" || ext == ".oct" || ext.compare(0, 4, ".mex") == 0;
    },
    // A toolbox function is callable by its file stem.
    [](std::string_view ext, bool library) { return ext == ".m" && !library; },
    SkipText,
    R"(
            abs accumarray acos acosd acosh addpath all ancestor angle annotation any area arrayfun
            asin asind asinh assert atan atan2 atan2d atand atanh audioread audiowrite axes axis bar
            barh besseli besselj besselk bessely bin2dec bitand bitcmp bitget bitor bitset bitshift
            bitxor blanks box break builtin calllib calendar cat categorical catch ceil cell
            cell2mat cell2struct cellfun char class classdef clear clc clf clock close colorbar
            colormap colon complex cond conj continue contour contourf conv conv2 corr corrcoef
            cos cosd cosh cov cummax cummin cumprod cumsum datetime deblank dec2bin dec2hex delete
            det diag diff dir disp double drawnow eig else elseif end eps error erf
            erfc eval evalin exist exp expm eye fclose feof feval fft fft2 fftn fftshift fgetl fgets
            figure fill filter find findall fix floor fopen for format fprintf fread freqz
            fscanf fseek ftell full function fwrite fzero gausswin gca gcf get global gradient grid
            hamming hann help hex2dec histogram hold hypot if ifft ifft2 ifftn ifftshift imag
            image imagesc import Inf input int8 int16 int32 int64 interp1 interp2 interp3 interpn
            intersect inv isa iscell ischar isempty isequal isfield isfinite isfloat isinf isinteger
            islogical ismember isnan isnumeric isreal issparse isstring isstruct isvector kron
            legend length linspace load log log10 log2 loglog logspace logical lower lu magic mat2cell
            mat2str max mean median mesh meshgrid min mkdir mod movmean movmedian nargout nargin
            NaN ndgrid ndims nextpow2 nnz norm num2cell num2str numel ode45 ones optimset otherwise
            path pause persistent pi pie plot plot3 polarplot polyval polyfit pow2 print prod
            pwd qr rand randi randn randperm rank rat readcell readmatrix readtable real regexp
            regexpi regexprep rem repmat resample reshape return rmdir rng roots round save saveas
            scatter semilogx semilogy set setdiff setenv setfield setxor shiftdim sign sin sind
            sinh size sort sortrows spalloc sparse sprintf sqrt sscanf std strcmp strcmpi
            strfind string strjoin strlength strrep strsplit strtrim struct structfun subplot sum
            surf svd switch sym table tan tand tanh tiledlayout tic title toc toeplitz trapz triu
            tril true false try type uint8 uint16 uint32 uint64 union unique upper var varargin
            varargout warning which while who whos writematrix writetable xlabel xlim ylabel ylim
            zeros zlabel zlim
        )"
};

} // namespace

extern constexpr LanguageIntelligence MatlabIntelligence = [] {
    LanguageIntelligence matlab{Language::Matlab};
    matlab.localSymbols = &symbols;
    return matlab;
}();

} // namespace edlite
