//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/identity/key_custody.h"

#include <openssl/crypto.h>

#include <stdexcept>

#include "dannan/identity/durable_file.h"
#include "dannan/identity/sealed_counters.h"
#include "dannan/net/codec.h"

namespace dannan::identity {
namespace {

constexpr std::array<uint8_t, 8> magic_v1{'D', 'N', 'N', 'K', 'E', 'Y', '0', '1'};
constexpr std::array<uint8_t, 8> magic_v2{'D', 'N', 'N', 'K', 'E', 'Y', '0', '2'};
constexpr uint8_t body_v1 = 1;
// An ML-DSA-87 key's PKCS#8 with its expanded form is under 8 KiB; the file is held well within this.
constexpr size_t max_file = 64 * 1024;

std::filesystem::path custody_path(const std::filesystem::path& state) { return state / "identity" / "custody"; }

std::span<const uint8_t> text(std::string_view s) { return {reinterpret_cast<const uint8_t*>(s.data()), s.size()}; }

// What the header says: its version, and how to find the root.
struct Header {
  int version = 2;
  KeySource::Kind kind = KeySource::Kind::credential;
  std::string credential;
  Argon2Costs costs;
  std::array<uint8_t, 16> salt{};
  std::array<uint8_t, 16> file_id{};
};

net::Bytes encode_header(const Header& header) {
  net::Writer writer;
  writer.raw(magic_v2);
  writer.u8(static_cast<uint8_t>(header.kind));
  if (header.kind == KeySource::Kind::credential) {
    writer.string(header.credential);
  } else {
    writer.u32(header.costs.memory_kib);
    writer.u32(header.costs.iterations);
    writer.u32(header.costs.lanes);
    writer.fixed(header.salt);
  }
  writer.fixed(header.file_id);
  return writer.take();
}

// Versions 1 and 2 share the header's layout; only the magic differs.
Header decode_header(net::Reader& reader, const Argon2Limits& limits) {
  Header out;
  const auto magic = reader.fixed<8>();
  if (magic == magic_v2) {
    out.version = 2;
  } else if (magic == magic_v1) {
    out.version = 1;
  } else {
    throw net::DecodeError("not a key custody file");
  }
  const auto kind = reader.u8();
  if (kind == static_cast<uint8_t>(KeySource::Kind::credential)) {
    out.kind = KeySource::Kind::credential;
    out.credential = reader.string(255);
  } else if (kind == static_cast<uint8_t>(KeySource::Kind::passphrase)) {
    out.kind = KeySource::Kind::passphrase;
    out.costs.memory_kib = reader.u32();
    out.costs.iterations = reader.u32();
    out.costs.lanes = reader.u32();
    // Checked before a passphrase is asked for or a byte is spent.
    if (!limits.admit(out.costs)) throw net::DecodeError("Argon2id costs beyond the ceiling");
    out.salt = reader.fixed<16>();
  } else {
    throw net::DecodeError("unknown key source");
  }
  out.file_id = reader.fixed<16>();
  return out;
}

Secret random_secret(crypto::Entropy& entropy, size_t size) {
  SecureBytes bytes(size);
  entropy.fill(bytes.span());
  return Secret(std::move(bytes));
}

template <size_t N>
std::array<uint8_t, N> random_array(crypto::Entropy& entropy) {
  std::array<uint8_t, N> out{};
  entropy.fill(out);
  return out;
}

// The root a credential holds: 32 raw bytes, or 64 hex digits with an
// optional line end, as an operator may have typed it.
Secret read_credential(storage::FileSystem& files, const KeySource& source) {
  if (source.credentials_directory.empty())
    throw std::runtime_error("the systemd credential " + source.credential + " is not loaded: CREDENTIALS_DIRECTORY is unset (LoadCredentialEncrypted=)");
  const auto path = source.credentials_directory / source.credential;
  auto opened = files.open(path, storage::OpenMode::reading());
  if (!opened && opened.error().kind == storage::ErrorClass::absent)
    throw std::runtime_error("the systemd credential " + source.credential + " is not loaded: no " + path.string());
  if (!opened) throw std::runtime_error("the systemd credential " + source.credential + " cannot be read: " + storage::describe(opened.error()));
  // Read straight into secure memory: the root never passes through an ordinary buffer.
  SecureBytes buffer(129);
  size_t got = 0;
  for (;;) {
    const auto read = opened.value()->read_at(got, std::span(buffer.data() + got, buffer.size() - got));
    if (!read) throw std::runtime_error("the systemd credential " + source.credential + " cannot be read: " + storage::describe(read.error()));
    if (read.value() == 0 || got + read.value() == buffer.size()) {
      got += read.value();
      break;
    }
    got += read.value();
  }
  if (got == 32) return Secret(buffer.span().first(32));
  while (got && (buffer.data()[got - 1] == '\n' || buffer.data()[got - 1] == '\r')) --got;
  if (got == 64) {
    SecureBytes root(32);
    const auto digit = [](uint8_t c) -> int {
      if (c >= '0' && c <= '9') return c - '0';
      if (c >= 'a' && c <= 'f') return c - 'a' + 10;
      if (c >= 'A' && c <= 'F') return c - 'A' + 10;
      return -1;
    };
    for (size_t i = 0; i < 32; ++i) {
      const int high = digit(buffer.data()[2 * i]);
      const int low = digit(buffer.data()[2 * i + 1]);
      if (high < 0 || low < 0) throw std::runtime_error("the systemd credential " + source.credential + " is not a key");
      root.data()[i] = static_cast<uint8_t>(high * 16 + low);
    }
    return Secret(std::move(root));
  }
  throw std::runtime_error("the systemd credential " + source.credential + " is not a key: 32 bytes or 64 hex digits expected");
}

crypto::PasswordCost cost_of(const Argon2Costs& costs) { return {costs.memory_kib, costs.iterations, costs.lanes}; }

Secret stretch(const crypto::PasswordHash& passwords, const KeySource& source, const Header& header) {
  if (!source.ask) throw std::runtime_error("key custody is under a passphrase and none can be asked for");
  // An empty passphrase is a passphrase (0.13.0, the audit; RFC 9106 allows it).
  const auto passphrase = source.ask();
  return passwords.derive(passphrase, header.salt, cost_of(header.costs), 32);
}

// The file as read, its header checked against the source; nothing is asked for or spent before.
struct Read {
  std::filesystem::path path;
  net::Bytes bytes;
  Header header;
  size_t header_size = 0;
};

std::runtime_error refused(const std::filesystem::path& path, const std::string& why) {
  return std::runtime_error("key custody at " + path.string() + " " + why);
}

Read read_file(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source) {
  Read out;
  out.path = custody_path(state);
  const auto stat = files.stat(out.path);
  if (!stat && stat.error().kind == storage::ErrorClass::absent)
    throw std::runtime_error("no key custody at " + out.path.string() + ": make it once, with the node's init");
  if (!stat) throw std::runtime_error("cannot read key custody at " + out.path.string() + ": " + storage::describe(stat.error()));
  if (stat.value().size > max_file) throw refused(out.path, "is not a custody file");
  auto held = storage::read_whole(files, out.path);
  if (!held) throw std::runtime_error("cannot read key custody at " + out.path.string() + ": " + storage::describe(held.error()));
  out.bytes.assign(held.value().begin(), held.value().end());
  try {
    net::Reader reader(out.bytes);
    out.header = decode_header(reader, source.limits);
    out.header_size = out.bytes.size() - reader.remaining();
  } catch (const net::DecodeError& error) {
    throw refused(out.path, std::string("is malformed: ") + error.what());
  }
  if (out.header.kind != source.kind)
    throw refused(out.path, out.header.kind == KeySource::Kind::credential ? "is under the systemd credential " + out.header.credential + ", not a passphrase"
                                                                           : "is under a passphrase, not a systemd credential");
  if (out.header.kind == KeySource::Kind::credential && out.header.credential != source.credential)
    throw refused(out.path, "is under the systemd credential " + out.header.credential + ", not " + source.credential);
  return out;
}

Secret root_for(storage::FileSystem& files, const Read& file, const KeySource& source, const crypto::PasswordHash& passwords) {
  if (file.header.kind == KeySource::Kind::credential) return read_credential(files, source);
  return stretch(passwords, source, file.header);
}

// Version 2's body, open: the node key's algorithm, its PKCS#8, the seal root.
struct Body {
  crypto::AlgorithmId algorithm = 0;
  Secret node_key;
  Secret seal_root;
};

Body open_v2(const Read& file, const Secret& root, const crypto::Suite& suite) {
  const auto& aead = suite.frames;
  try {
    net::Reader reader(std::span(file.bytes).subspan(file.header_size));
    const auto nonce = reader.view(aead.nonce_size());
    const auto sealed = reader.bytes(max_file);
    reader.finish();
    const auto key = suite.kdf.derive(root.reveal(), file.header.file_id, text("dannan/custody/2"), aead.key_size());
    const auto plain = aead.open(key.reveal(), nonce, sealed, std::span(file.bytes).first(file.header_size));
    if (!plain) throw refused(file.path, "does not open: the key is not the one it was made under, or the file was altered");
    net::Reader fields(plain->reveal());
    Body out;
    out.algorithm = fields.u16();
    const auto key_size = fields.u32();
    if (key_size > plain->size()) throw refused(file.path, "is malformed");
    out.node_key = Secret(fields.view(key_size));
    out.seal_root = Secret(fields.view(32));
    fields.finish();
    return out;
  } catch (const net::DecodeError& error) {
    throw refused(file.path, std::string("is malformed: ") + error.what());
  }
}

// Version 1's seal root; its node key (ES256 or Ed25519) is passed over, never used again.
Secret open_v1(const Read& file, const Secret& root, const CustodyV1& v1) {
  try {
    net::Reader reader(std::span(file.bytes).subspan(file.header_size));
    const auto nonce = reader.fixed<12>();
    const auto tag = reader.fixed<16>();
    const auto ciphertext = reader.bytes(max_file);
    reader.finish();
    net::Bytes sealed(ciphertext.begin(), ciphertext.end());
    sealed.insert(sealed.end(), tag.begin(), tag.end());
    const auto key = v1.kdf.derive(root.reveal(), file.header.file_id, text("dannan/custody/1"), v1.seal.key_size());
    const auto plain = v1.seal.open(key.reveal(), nonce, sealed, std::span(file.bytes).first(file.header_size));
    if (!plain) throw refused(file.path, "does not open: the key is not the one it was made under, or the file was altered");
    net::Reader fields(plain->reveal());
    if (fields.u8() != body_v1) throw refused(file.path, "has a body version this build does not know");
    const auto key_size = fields.u32();
    if (key_size > plain->size()) throw refused(file.path, "is malformed");
    (void)fields.view(key_size);
    Secret seal_root(fields.view(32));
    fields.finish();
    return seal_root;
  } catch (const net::DecodeError& error) {
    throw refused(file.path, std::string("is malformed: ") + error.what());
  }
}

// Version 2's file under `root`: a new node key and the seal root given, sealed.
std::string seal_v2(const Header& header, const Secret& root, const Secret& node_key, const Secret& seal_root, const crypto::Suite& suite) {
  const auto& aead = suite.frames;
  // The body is assembled in secure memory, sealed, then wiped.
  SecureBytes body(2 + 4 + node_key.size() + seal_root.size());
  net::Writer prefix;
  prefix.u16(suite.identity.id());
  prefix.u32(static_cast<uint32_t>(node_key.size()));
  std::copy(prefix.data().begin(), prefix.data().end(), body.data());
  std::copy(node_key.reveal().begin(), node_key.reveal().end(), body.data() + 6);
  std::copy(seal_root.reveal().begin(), seal_root.reveal().end(), body.data() + 6 + node_key.size());
  const auto header_bytes = encode_header(header);
  const auto key = suite.kdf.derive(root.reveal(), header.file_id, text("dannan/custody/2"), aead.key_size());
  net::Bytes nonce(aead.nonce_size());
  suite.entropy.fill(nonce);
  const auto sealed = aead.seal(key.reveal(), nonce, body.span(), header_bytes);
  net::Writer file;
  file.raw(header_bytes);
  file.raw(nonce);
  file.bytes(sealed);
  return std::string(reinterpret_cast<const char*>(file.data().data()), file.data().size());
}

}  // namespace

KeySource KeySource::systemd_credential(std::string name, std::filesystem::path directory) {
  if (name.empty() || name.find('/') != std::string::npos) throw std::invalid_argument("a credential name is a file name");
  KeySource out;
  out.kind = Kind::credential;
  out.credential = std::move(name);
  out.credentials_directory = std::move(directory);
  return out;
}

KeySource KeySource::systemd_credential(std::string name, const config::Environment& environment) {
  return systemd_credential(std::move(name), std::filesystem::path(environment.get("CREDENTIALS_DIRECTORY").value_or("")));
}

KeySource KeySource::typed_passphrase(std::function<Secret()> ask, Argon2Costs costs) {
  KeySource out;
  out.kind = Kind::passphrase;
  out.ask = std::move(ask);
  out.costs = costs;
  return out;
}

KeySource KeySource::passphrase_variable(const config::Environment& environment, std::string variable, Argon2Costs costs) {
  return typed_passphrase(
      [&environment, variable = std::move(variable)] {
        auto value = environment.get(variable);
        if (!value || value->empty()) throw std::runtime_error("the passphrase variable " + variable + " is empty");
        Secret out(std::span(reinterpret_cast<const uint8_t*>(value->data()), value->size()));
        OPENSSL_cleanse(value->data(), value->size());
        return out;
      },
      costs);
}

KeyCustody::KeyCustody(const crypto::Suite& suite, Secret node_key, Secret seal_root)
    : _signer(suite.identity), _kdf(suite.kdf), _node_key(std::move(node_key)), _public_key(_signer.public_key(_node_key)), _seal_root(std::move(seal_root)) {}

bool KeyCustody::exists(storage::FileSystem& files, const std::filesystem::path& state) {
  const auto stat = files.stat(custody_path(state));
  if (stat) return true;
  if (stat.error().kind == storage::ErrorClass::absent) return false;
  throw std::runtime_error("cannot read key custody at " + custody_path(state).string() + ": " + storage::describe(stat.error()));
}

std::optional<Secret> KeyCustody::create(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite) {
  return make(files, state, source, suite, false);
}

void KeyCustody::adopt(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite) {
  (void)make(files, state, source, suite, true);
}

std::optional<Secret> KeyCustody::make(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite,
                                       bool adopted) {
  if (exists(files, state)) throw std::runtime_error("key custody already exists at " + custody_path(state).string() + ": it is never replaced");
  Header header;
  header.kind = source.kind;
  header.credential = source.credential;
  header.costs = source.costs;
  header.salt = random_array<16>(suite.entropy);
  header.file_id = random_array<16>(suite.entropy);
  std::optional<Secret> root;
  std::optional<Secret> stretched;
  if (source.kind == KeySource::Kind::credential) {
    // Adopted, the operator's own root, read before anything is written; made, a new one.
    root = adopted ? read_credential(files, source) : random_secret(suite.entropy, 32);
  } else {
    if (!source.ask) throw std::invalid_argument("a passphrase source needs a way to ask");
    if (!source.limits.admit(source.costs)) throw std::invalid_argument("custody's costs are past the limits it would be opened with: raise the limits");
    stretched = stretch(suite.passwords, source, header);
  }
  const auto contents = seal_v2(header, root ? *root : *stretched, suite.identity.generate(), random_secret(suite.entropy, 32), suite);
  // Created, never replaced: two inits racing cannot both make custody.
  try {
    durable_create_file(custody_path(state), contents, files);
  } catch (const std::filesystem::filesystem_error& error) {
    if (error.code() == std::errc::file_exists)
      throw std::runtime_error("key custody already exists at " + custody_path(state).string() + ": it is never replaced");
    throw;
  }
  // An adopted root is the operator's already: nothing is handed back.
  if (adopted) return std::nullopt;
  return root;
}

KeyCustody KeyCustody::open(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite) {
  return open_with(files, state, source, suite, nullptr);
}

std::pair<KeyCustody, std::optional<Secret>> KeyCustody::create_and_open(storage::FileSystem& files, const std::filesystem::path& state,
                                                                         const KeySource& source, const crypto::Suite& suite) {
  auto root = create(files, state, source, suite);
  auto custody = open_with(files, state, source, suite, root ? &*root : nullptr);
  return {std::move(custody), std::move(root)};
}

KeyCustody KeyCustody::open_with(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite,
                                 const Secret* given) {
  const auto file = read_file(files, state, source);
  if (file.header.version == 1) throw refused(file.path, "is version 1: stop the node and run `dannan-custody upgrade` once");
  std::optional<Secret> computed;
  const Secret& root = given ? *given : computed.emplace(root_for(files, file, source, suite.passwords));
  auto body = open_v2(file, root, suite);
  if (body.algorithm != suite.identity.id())
    throw refused(file.path, "holds a node key of algorithm " + std::to_string(body.algorithm) + ", and this node signs with algorithm " +
                                 std::to_string(suite.identity.id()));
  try {
    return KeyCustody(suite, std::move(body.node_key), std::move(body.seal_root));
  } catch (const std::invalid_argument&) {
    throw refused(file.path, "holds a node key that is not its algorithm's");
  }
}

KeyCustody KeyCustody::upgrade(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite,
                               const CustodyV1& v1) {
  const auto file = read_file(files, state, source);
  if (file.header.version != 1) throw refused(file.path, "is version 2 already");
  const auto root = root_for(files, file, source, suite.passwords);
  auto seal_root = open_v1(file, root, v1);
  // The counters first: a crash before custody is rewritten leaves them under the new key, which
  // the run after finds, since the seal root and so the key are the same.
  const auto key = [&](const crypto::Kdf& kdf) { return kdf.derive(seal_root.reveal(), {}, text(counters_label), 32); };
  const auto counters = files.stat(state / "identity" / "counters");
  if (counters) {
    try {
      SealedCounters(files, state, key(v1.kdf), suite.entropy).rekey(key(suite.kdf));
    } catch (const std::runtime_error&) {
      (void)SealedCounters(files, state, key(suite.kdf), suite.entropy);
    }
  } else if (counters.error().kind != storage::ErrorClass::absent) {
    throw std::runtime_error("cannot read the node-local counters under " + state.string() + ": " + storage::describe(counters.error()));
  }
  Header header = file.header;
  header.version = 2;
  const auto node_key = suite.identity.generate();
  durable_replace_file(file.path, seal_v2(header, root, node_key, seal_root, suite), files);
  return KeyCustody(suite, Secret(node_key.reveal()), std::move(seal_root));
}

SealedCounters KeyCustody::counters(storage::FileSystem& files, const std::filesystem::path& state, const KeySource& source, const crypto::Suite& suite,
                                    const CustodyV1& v1) {
  // Custody is read first: an upgrade beside this one re-seals the counters before it replaces the
  // custody, so a version 2 custody's counters are never still under the old key.
  const auto file = read_file(files, state, source);
  const auto root = root_for(files, file, source, suite.passwords);
  const auto seal_root = file.header.version == 1 ? open_v1(file, root, v1) : open_v2(file, root, suite).seal_root;
  const auto key = [&](const crypto::Kdf& kdf) { return kdf.derive(seal_root.reveal(), {}, text(counters_label), 32); };
  if (file.header.version == 1) {
    try {
      return SealedCounters(files, state, key(v1.kdf), suite.entropy);
    } catch (const std::runtime_error&) {
      // Re-sealed by an upgrade that was cut short, or altered: the new key tells.
    }
  }
  return SealedCounters(files, state, key(suite.kdf), suite.entropy);
}

Secret KeyCustody::derive(const crypto::Kdf& kdf, std::string_view label, size_t size) const {
  if (label.empty()) throw std::invalid_argument("a derived key needs a label");
  return kdf.derive(_seal_root.reveal(), {}, text(label), size);
}

}  // namespace dannan::identity
