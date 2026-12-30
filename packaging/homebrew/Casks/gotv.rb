cask "gotv" do
  version "0.9.34"
  sha256 "54785c0d12d5564a18a4c32fe4e5131704d205cf2db107b77532840b689dca21"

  url "https://github.com/isthaison/gotv/releases/download/v#{version}/gotv-#{version}-macos.pkg"
  name "GoTV"
  desc "Open-source Vietnamese input method (Telex/VNI)"
  homepage "https://github.com/isthaison/gotv"

  livecheck do
    url :homepage
    strategy :github_latest
  end

  pkg "gotv-#{version}-macos.pkg"

  uninstall pkgutil: [
    "io.github.isthaison.gotv",
    "vn.gotv.inputmethod.GoTV",
    "org.freedesktop.IBus.GoTV",
  ]

  caveats <<~EOS
    GoTV chưa được notarize. Nếu macOS chặn bộ cài, mở
    System Settings → Privacy & Security và bấm "Open Anyway",
    hoặc chạy: sudo installer -pkg <file.pkg> -target /

    Sau khi cài, thêm GoTV trong
    System Settings → Keyboard → Input Sources → + → Vietnamese.
  EOS
end
