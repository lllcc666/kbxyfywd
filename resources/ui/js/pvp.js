        // 万妖盛会PVP功能
        document.addEventListener('DOMContentLoaded', function() {
            // 自动匹配按钮
            const autoMatchBtn = document.getElementById('battlesix-auto-match');
            if (autoMatchBtn) {
                autoMatchBtn.onclick = function() {
                    const matchCountInput = document.getElementById('battlesix-match-count');
                    const matchCount = matchCountInput ? parseInt(matchCountInput.value) || 1 : 1;
                    if (window.chrome && window.chrome.webview && window.chrome.webview.postMessage) {
                        window.chrome.webview.postMessage({
                            type: 'battlesix_auto_match',
                            matchCount: matchCount
                        });
                    }
                };
            }

            // 取消匹配按钮
            const cancelMatchBtn = document.getElementById('battlesix-cancel-match');
            if (cancelMatchBtn) {
                cancelMatchBtn.onclick = function() {
                    if (window.chrome && window.chrome.webview && window.chrome.webview.postMessage) {
                        window.chrome.webview.postMessage({
                            type: 'battlesix_cancel_match'
                        });
                    }
                };
            }

            renderSpiritRecord('点击右上角按钮查看赠送记录或接收记录。', '等待加载');
        });
