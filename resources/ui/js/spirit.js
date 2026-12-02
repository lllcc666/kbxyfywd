        // ============================================
        // 精魄赠送系统功能
        // ============================================

        // 精魄系统状态
        let spiritState = {
            dailyOut: 0,
            weeklyOut: 0,
            spiritList: [],
            selectedSpirit: null,
            lastRecordType: 0
        };
        let spiritVerification = null;
        let spiritPendingGift = null;
        let spiritSending = false;

        function updateSpiritGiftButton() {
            document.getElementById('spirit-gift-btn').disabled = Boolean(spiritVerification || spiritPendingGift || spiritSending);
        }

        function getSpiritRecipientId() {
            const value = document.getElementById('spirit-friend-id').value.trim();
            // 原生使用 Windows 的 _wtol（有符号 32 位）。
            const MAX_PLAYER_ID = 2147483647;
            const id = Number(value);
            return /^\d+$/.test(value) && id > 0 && id <= MAX_PLAYER_ID ? id : 0;
        }

        function isSpiritGiftCurrent(gift) {
            return getSpiritRecipientId() === gift.friendId &&
                spiritState.selectedSpirit?.eggId === gift.eggId &&
                spiritState.dailyOut > 0 && spiritState.weeklyOut > 0;
        }

        function getSpiritDisplayName(spirit) {
            if (!spirit) {
                return '未知精魄';
            }
            const name = spirit.name || ('妖怪ID ' + spirit.eggIid);
            return '【' + name + '】精魄';
        }

        function getSpiritTypeName(type) {
            return type === 1 ? '普通' : type === 2 ? '稀有' : '特殊';
        }

        function getSpiritCharacterName(spirit) {
            if (!spirit) {
                return '未知性格';
            }
            return spirit.characterName || (spirit.character > 0 ? ('性格' + spirit.character) : '未知性格');
        }

        function formatSpiritDate(ts) {
            if (!ts) {
                return '未知时间';
            }
            const date = new Date(ts * 1000);
            if (Number.isNaN(date.getTime())) {
                return '未知时间';
            }
            return date.getFullYear() + '-' +
                String(date.getMonth() + 1).padStart(2, '0') + '-' +
                String(date.getDate()).padStart(2, '0');
        }

        function getSpiritSkillSummary(spirit) {
            if (!spirit || !Array.isArray(spirit.skillNames) || !spirit.skillNames.length) {
                return '无技能';
            }
            return spirit.skillNames.slice(0, 3).join(' / ');
        }

        function getSpiritSelectedSummary(spirit) {
            if (!spirit) {
                return '无';
            }
            return getSpiritDisplayName(spirit) + '｜' +
                getSpiritTypeName(spirit.eggType) + '｜' +
                (spirit.elemName || '未知系别') + '｜' +
                getSpiritCharacterName(spirit) + '｜' +
                formatSpiritDate(spirit.bornTime) + '｜' +
                getSpiritSkillSummary(spirit);
        }

        function getSpiritHistoryNameById(spiritId) {
            const matched = spiritState.spiritList.find(spirit => spirit.eggIid === spiritId);
            return matched && matched.name ? matched.name : ('ID:' + spiritId);
        }

        function escapeSpiritHtml(text) {
            return String(text == null ? '' : text)
                .replace(/&/g, '&amp;')
                .replace(/</g, '&lt;')
                .replace(/>/g, '&gt;')
                .replace(/"/g, '&quot;')
                .replace(/'/g, '&#39;');
        }

        function renderSpiritRecord(text, title) {
            const panel = document.getElementById('spirit-record-panel');
            const titleEl = document.getElementById('spirit-record-title');
            if (titleEl) {
                titleEl.textContent = title || '记录面板';
            }
            if (panel) {
                panel.textContent = text || '暂无记录';
                panel.scrollTop = 0;
            }
        }

        function requestSpiritOpenUi() {
            if (window.chrome && window.chrome.webview && window.chrome.webview.postMessage) {
                window.chrome.webview.postMessage({
                    type: 'spiritCollect',
                    action: 'open_ui'
                });
            }
        }

        function requestSpiritList() {
            if (window.chrome && window.chrome.webview && window.chrome.webview.postMessage) {
                window.chrome.webview.postMessage({
                    type: 'spiritCollect',
                    action: 'getSpirits'
                });
            }
        }

        function refreshSpiritPanel() {
            updateSpiritStatus('正在刷新精魄数据...', 'info');
            requestSpiritOpenUi();
            setTimeout(function() {
                requestSpiritList();
            }, 80);
        }

        // 获取精魄列表
        function getSpiritList() {
            updateSpiritStatus('正在获取精魄列表...', 'info');
            requestSpiritList();
        }

        // 显示精魄列表
        function renderSpiritList() {
            const container = document.getElementById('spirit-list');
            if (!container) return;

            if (!spiritState.spiritList.length) {
                spiritState.selectedSpirit = null;
                document.getElementById('spirit-selected').textContent = '无';
                container.innerHTML = '<div class="spirit-list-empty">暂无精魄</div>';
                return;
            }

            if (spiritState.selectedSpirit) {
                const selected = spiritState.spiritList.find(spirit => spirit.eggId === spiritState.selectedSpirit.eggId);
                spiritState.selectedSpirit = selected || null;
            }

            document.getElementById('spirit-selected').textContent = getSpiritSelectedSummary(spiritState.selectedSpirit);

            let html = '<div class="spirit-list-grid">';
            spiritState.spiritList.forEach(spirit => {
                const isSelected = spiritState.selectedSpirit && spiritState.selectedSpirit.eggId === spirit.eggId;
                html += '<div class="spirit-item' + (isSelected ? ' selected' : '') + '" onclick="selectSpirit(' + spirit.eggId + ')" title="' + escapeSpiritHtml(getSpiritSkillSummary(spirit)) + '">' +
                    '<div class="spirit-item-top">' +
                        '<span class="spirit-item-name">' + escapeSpiritHtml(getSpiritDisplayName(spirit)) + '</span>' +
                        '<span class="spirit-item-tag">#' + spirit.eggId + '</span>' +
                        '<div class="spirit-item-chips">' +
                            '<span class="spirit-mini-chip">' + escapeSpiritHtml(getSpiritTypeName(spirit.eggType)) + '</span>' +
                            '<span class="spirit-mini-chip">' + escapeSpiritHtml(spirit.elemName || '未知系别') + '</span>' +
                            '<span class="spirit-mini-chip">' + escapeSpiritHtml(getSpiritCharacterName(spirit)) + '</span>' +
                        '</div>' +
                    '</div>' +
                '</div>';
            });
            html += '</div>';
            container.innerHTML = html;
        }

        // 选择精魄
        function selectSpirit(eggId) {
            const spirit = spiritState.spiritList.find(s => s.eggId === eggId);
            if (spirit) {
                spiritState.selectedSpirit = spirit;
                document.getElementById('spirit-selected').textContent = getSpiritSelectedSummary(spirit);
                renderSpiritList();
            }
        }

        // 验证并赠送精魄
        function verifyAndSendSpirit() {
            if (spiritVerification || spiritPendingGift || spiritSending) return;
            const friendId = getSpiritRecipientId();
            if (!friendId) {
                updateSpiritStatus('请输入有效的数字卡布号', 'error');
                return;
            }
            const selected = spiritState.selectedSpirit;
            if (!selected) {
                updateSpiritStatus('请先选择要赠送的精魄', 'error');
                return;
            }
            if (spiritState.dailyOut <= 0 || spiritState.weeklyOut <= 0) {
                updateSpiritStatus(spiritState.dailyOut <= 0 ? '今日赠送次数已用完' : '本周赠送次数已用完', 'error');
                return;
            }
            if (!window.chrome?.webview?.postMessage) {
                updateSpiritStatus('当前环境无法验证玩家', 'error');
                return;
            }
            // 原生确认仅返回姓名，不能同时等待两个未关联的验证请求。
            spiritVerification = { friendId, eggId: selected.eggId, spiritName: getSpiritDisplayName(selected) };
            updateSpiritGiftButton();
            updateSpiritStatus('正在验证玩家信息…', 'info');
            try {
                window.chrome.webview.postMessage({ type: 'spiritCollect', action: 'verifyPlayer', friendId });
            } catch (error) {
                spiritVerification = null;
                updateSpiritGiftButton();
                updateSpiritStatus('无法提交玩家验证请求', 'error');
            }
        }

        // 获取历史记录
        function getSpiritRecord(type) {
            spiritState.lastRecordType = type;
            updateSpiritStatus('正在获取' + (type === 1 ? '赠送' : '接收') + '记录...', 'info');
            renderSpiritRecord('正在加载' + (type === 1 ? '赠送' : '接收') + '记录...', type === 1 ? '赠送记录' : '接收记录');
            if (window.chrome && window.chrome.webview && window.chrome.webview.postMessage) {
                window.chrome.webview.postMessage({
                    type: 'spiritCollect',
                    action: 'history',
                    recordType: type
                });
            }
        }

        // 更新精魄系统状态显示
        function updateSpiritStatus(text, type) {
            const statusEl = document.getElementById('spirit-status');
            if (statusEl) {
                statusEl.textContent = text;
                statusEl.style.color = type === 'error' ? '#c62828' : type === 'success' ? '#2e7d32' : 'var(--color-text-tertiary)';
            }
        }

        function hideSpiritConfirmDialog() {
            const overlay = document.getElementById('spirit-confirm-overlay');
            if (overlay) {
                overlay.classList.remove('show');
            }
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({ type: 'spirit-confirm-dialog-hide' });
            }
            spiritPendingGift = null;
            updateSpiritGiftButton();
        }

        function showSpiritConfirmDialog(playerName, gift) {
            const overlay = document.getElementById('spirit-confirm-overlay');
            const messageEl = document.getElementById('spirit-confirm-message');
            const confirmBtn = document.getElementById('spirit-confirm-accept');
            const cancelBtn = document.getElementById('spirit-confirm-cancel');
            spiritPendingGift = gift;
            updateSpiritGiftButton();
            window.chrome.webview.postMessage({ type: 'spirit-confirm-dialog-show' });
            messageEl.textContent = '确定要将【' + gift.spiritName + '】赠送给【' + playerName + '】（卡布号 ' + gift.friendId + '）吗？';

            cancelBtn.onclick = function() {
                hideSpiritConfirmDialog();
                updateSpiritStatus('已取消赠送', 'info');
            };
            overlay.onclick = function(event) {
                if (event.target === overlay) {
                    hideSpiritConfirmDialog();
                    updateSpiritStatus('已取消赠送', 'info');
                }
            };

            confirmBtn.onclick = function() {
                if (spiritPendingGift !== gift) return;
                if (!isSpiritGiftCurrent(gift)) {
                    hideSpiritConfirmDialog();
                    updateSpiritStatus('赠送对象、精魄或剩余次数已变化，请重新验证', 'error');
                    return;
                }
                spiritSending = true;
                hideSpiritConfirmDialog();
                try {
                    window.chrome.webview.postMessage({ type: 'spiritCollect', action: 'sendSpirit', friendId: gift.friendId, eggId: gift.eggId });
                    updateSpiritStatus('正在发送精魄…', 'info');
                } catch (error) {
                    spiritSending = false;
                    updateSpiritGiftButton();
                    updateSpiritStatus('无法提交精魄赠送请求', 'error');
                }
            };

            updateSpiritStatus('玩家验证成功，请确认赠送对象', 'info');
            overlay.classList.add('show');
        }

        // 接收C++发送的精魄系统数据
        window.handleSpiritCollectData = function(data) {
            switch(data.type) {
                case 'spiritState':
                    spiritState.dailyOut = data.data.dOut;
                    spiritState.weeklyOut = data.data.wOut;
                    document.getElementById('spirit-daily-out').textContent = data.data.dOut;
                    document.getElementById('spirit-weekly-out').textContent = data.data.wOut;
                    updateSpiritStatus('赠送状态已更新', 'success');
                    break;
                case 'spiritList':
                    spiritState.spiritList = data.data || [];
                    renderSpiritList();
                    updateSpiritStatus('已获取 ' + spiritState.spiritList.length + ' 个精魄', 'success');
                    break;
                case 'confirm': {
                    const gift = spiritVerification;
                    if (!gift) break;
                    spiritVerification = null;
                    updateSpiritGiftButton();
                    if (!isSpiritGiftCurrent(gift) || typeof data.playerName !== 'string' || !data.playerName.trim()) {
                        updateSpiritStatus('玩家或精魄信息已变化或无效，请重新验证', 'error');
                        break;
                    }
                    showSpiritConfirmDialog(data.playerName, gift);
                    break;
                }
                case 'alert':
                    if (!spiritVerification && !spiritSending) break;
                    spiritVerification = null;
                    spiritSending = false;
                    updateSpiritGiftButton();
                    updateSpiritStatus(data.message, 'error');
                    break;
                case 'history':
                    if (data.recordType !== spiritState.lastRecordType) break;
                    let recordText = data.recordType === 1 ? '赠送记录:\n' : '接收记录:\n';
                    if (data.json) {
                        try {
                            const recordList = JSON.parse(data.json);
                            if (Array.isArray(recordList) && recordList.length > 0) {
                                recordList.forEach(item => {
                                    if (Array.isArray(item) && item.length >= 5) {
                                        const date = new Date(item[3] * 1000);
                                        const dateText = date.getFullYear() + '年' + (date.getMonth() + 1) + '月' + date.getDate() + '日';
                                        const spiritName = getSpiritHistoryNameById(item[2]);
                                        if (item[4] === 2) {
                                            recordText += '【' + dateText + '】【' + item[1] + '】赠送你一个【' + spiritName + '精魄】\n';
                                        } else {
                                            recordText += '【' + dateText + '】你赠送给【' + item[1] + '】一个【' + spiritName + '精魄】\n';
                                        }
                                    }
                                });
                            } else {
                                recordText += '暂无记录';
                            }
                        } catch (e) {
                            recordText += data.json;
                        }
                    } else {
                        recordText += '暂无记录';
                    }
                    renderSpiritRecord(recordText, data.recordType === 1 ? '赠送记录' : '接收记录');
                    updateSpiritStatus('记录已显示', 'success');
                    break;
                case 'sendSuccess':
                    if (!spiritSending) break;
                    spiritSending = false;
                    updateSpiritGiftButton();
                    updateSpiritStatus(data.message || '精魄赠送成功！', 'success');
                    // 重新获取精魄列表
                    setTimeout(() => getSpiritList(), 500);
                    break;
            }
        };
