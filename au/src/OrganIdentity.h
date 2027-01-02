// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "petitorgue/LoadControl.h"
#include <CommonCrypto/CommonDigest.h>
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace petitorgue::au {
// Version 1 identifies the exact ODF bytes, independently of its path/name.
// It does not identify sample contents or prove that two sample sets are equal.
struct OrganIdentity {
  std::string definitionSHA256;
  bool operator==(const OrganIdentity &) const = default;
};
inline bool validIdentityDigest(const std::string &value) noexcept {
  if(value.size()!=64)return false;
  for(char c:value)if(!((c>='0' && c<='9') || (c>='a' && c<='f')))return false;
  return true;
}
// Control/loader lane only. Fixed memory, cancellable, regular files only.
inline OrganIdentity readOrganIdentity(const std::string &path,const LoadControl *control=nullptr) {
  if(control)control->check();
  const int descriptor=::open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NONBLOCK);
  if(descriptor<0)throw std::runtime_error(std::string("Cannot read organ definition identity: ")+std::strerror(errno));
  struct File {int value;~File(){::close(value);}} file{descriptor};
  struct stat before{},after{};
  if(::fstat(descriptor,&before) || !S_ISREG(before.st_mode))throw std::runtime_error("Organ identity requires a regular definition file.");
  CC_SHA256_CTX context;CC_SHA256_Init(&context);
  std::array<unsigned char,65536> buffer;
  for(;;) {
    if(control)control->check();
    const auto count=::read(descriptor,buffer.data(),buffer.size());
    if(count<0){if(errno==EINTR)continue;throw std::runtime_error(std::string("Cannot read organ definition identity: ")+std::strerror(errno));}
    if(!count)break;
    CC_SHA256_Update(&context,buffer.data(),CC_LONG(count));
  }
  if(::fstat(descriptor,&after) || before.st_size!=after.st_size ||
     before.st_mtimespec.tv_sec!=after.st_mtimespec.tv_sec || before.st_mtimespec.tv_nsec!=after.st_mtimespec.tv_nsec ||
     before.st_ctimespec.tv_sec!=after.st_ctimespec.tv_sec || before.st_ctimespec.tv_nsec!=after.st_ctimespec.tv_nsec)
    throw std::runtime_error("The organ definition changed while its identity was being read. Try loading it again.");
  std::array<unsigned char,CC_SHA256_DIGEST_LENGTH> digest;CC_SHA256_Final(digest.data(),&context);
  constexpr char hex[]="0123456789abcdef";OrganIdentity result;result.definitionSHA256.resize(64);
  for(unsigned n=0;n<digest.size();++n){result.definitionSHA256[2*n]=hex[digest[n]>>4];result.definitionSHA256[2*n+1]=hex[digest[n]&15];}
  return result;
}
}
