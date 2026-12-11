// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "DiskFilePreview.h"

namespace pom2
{
bool previewLegacyDocument(const std::string& filesystem, unsigned type, unsigned aux,
                           const std::string& name, const std::vector<uint8_t>& bytes,
                           DiskFilePreview& result);
void previewFotoPair(const std::vector<uint8_t>& first, const std::vector<uint8_t>& second,
                     DiskFilePreview& out);
bool previewGuestGraphic(unsigned type, unsigned aux, const std::string& name,
                         const std::vector<uint8_t>& bytes, const std::string& path,
                         const ReadPreviewSibling& sibling, DiskFilePreview& out);
void previewWordProcessor(const std::vector<uint8_t>&, const char*, DiskFilePreview&);
bool previewVisiCalc(const std::vector<uint8_t>& bytes, DiskFilePreview& out);
bool previewTextDocument(const std::string& fs, unsigned type, unsigned aux, const std::string& name,
                         const std::vector<uint8_t>& bytes, DiskFilePreview& out);
bool previewAppleScreen(unsigned type, unsigned aux, const std::string& name,
                        const std::vector<uint8_t>& bytes, DiskFilePreview& result);
bool previewClassicDocument(unsigned type, const std::string& name, const std::vector<uint8_t>& bytes,
                            DiskFilePreview& out);
bool previewGlyphs(unsigned type, unsigned aux, const std::string& name, const std::vector<uint8_t>& bytes,
                   DiskFilePreview& result);
bool previewAuthoredPicture(unsigned type, unsigned aux, const std::string& name,
                            const std::vector<uint8_t>& bytes, DiskFilePreview& result);
bool previewGraphic(unsigned type, unsigned aux, const std::string& name, const std::vector<uint8_t>& bytes,
                    DiskFilePreview& result);
} // namespace pom2
