#!/usr/bin/env bash
# Thư viện dùng chung cho các script dựng repository (APT/RPM).
# Không chạy trực tiếp; được `source` từ scripts/build-*-repo.sh.
#
# Cần: curl. Tôn trọng GH_TOKEN nếu có (CI) để tránh rate limit GitHub API.

# In ra URL asset của release khớp regex (mỗi dòng một URL).
#   gotv_release_assets <version> <regex>
gotv_release_assets() {
    local version="$1" regex="$2"
    local api="https://api.github.com/repos/isthaison/gotv/releases/tags/v${version}"
    local auth=()
    [[ -n "${GH_TOKEN:-}" ]] && auth=(-H "Authorization: Bearer ${GH_TOKEN}")
    curl -fsSL "${auth[@]}" "$api" \
        | grep -oE 'https://[^"]+/releases/download/[^"]+' \
        | grep -E "$regex" \
        | sort -u
}

# Tải asset, chờ CI upload xong (tối đa wait_seconds).
#   gotv_download_assets <version> <regex> <dest_dir> <min_count> [wait_seconds]
gotv_download_assets() {
    local version="$1" regex="$2" dest="$3" min_count="$4" wait_seconds="${5:-900}"
    local deadline=$(( $(date +%s) + wait_seconds ))
    local urls=()
    while :; do
        mapfile -t urls < <(gotv_release_assets "$version" "$regex" || true)
        if (( ${#urls[@]} >= min_count )); then
            local u
            for u in "${urls[@]}"; do
                curl -fsSL --retry 3 -o "$dest/$(basename "$u")" "$u"
            done
            return 0
        fi
        if (( $(date +%s) >= deadline )); then
            echo "Hết thời gian chờ asset v${version} (cần ${min_count}, thấy ${#urls[@]})." >&2
            return 1
        fi
        echo "   … asset chưa sẵn sàng (${#urls[@]}/${min_count}), thử lại sau 15s" >&2
        sleep 15
    done
}
