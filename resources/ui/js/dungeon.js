        // 原生未覆盖全部失败路径；未收到结果时仍可请求停止。
        let dungeonJumpState = 'idle';
        function setDungeonJumpState(state) {
            dungeonJumpState = state;
            document.getElementById('dungeon-layer-input').disabled = state !== 'idle';
            document.getElementById('dungeon-jump-btn').disabled = state !== 'idle';
            document.getElementById('dungeon-stop-btn').disabled = state !== 'requested';
        }

        function startDungeonJump() {
            if (dungeonJumpState !== 'idle') return;
            const input = document.getElementById('dungeon-layer-input');
            const targetLayer = input.valueAsNumber;
            if (!Number.isInteger(targetLayer) || !input.validity.valid) {
                updateDungeonStatus('请输入 ' + input.min + '–' + input.max + ' 之间的整数层数', 'error');
                return;
            }
            if (!window.chrome || !window.chrome.webview || !window.chrome.webview.postMessage) {
                updateDungeonStatus('当前环境无法提交跳层请求', 'error');
                return;
            }
            setDungeonJumpState('requested');
            updateDungeonStatus('正在请求跳转到第' + targetLayer + '层…', 'info');
            try {
                window.chrome.webview.postMessage({ type: 'dungeon_jump_start', targetLayer });
            } catch (error) {
                setDungeonJumpState('idle');
                updateDungeonStatus('无法提交跳层请求', 'error');
            }
        }

        function stopDungeonJump() {
            if (dungeonJumpState !== 'requested') return;
            setDungeonJumpState('stopping');
            updateDungeonStatus('正在请求停止跳层…', 'info');
            try {
                window.chrome.webview.postMessage({ type: 'dungeon_jump_stop' });
            } catch (error) {
                setDungeonJumpState('requested');
                updateDungeonStatus('无法提交停止请求', 'error');
            }
        }

        function updateDungeonStatus(text, type) {
            const status = document.getElementById('dungeon-status-text');
            status.textContent = text;
            status.style.color = type === 'error' ? '#c62828' : type === 'success' ? '#2e7d32' : 'var(--color-text-secondary)';
        }

        window.updateDungeonJumpStatus = function(text) {
            if (dungeonJumpState === 'stopping' && text === '副本跳层：已停止') {
                setDungeonJumpState('idle');
                updateDungeonStatus(text, 'info');
            } else if (text === '副本跳层：启动失败') {
                setDungeonJumpState('idle');
                updateDungeonStatus(text, 'error');
            } else if (text === '副本跳层：仍在收尾，请稍后再确认') {
                setDungeonJumpState('requested');
                updateDungeonStatus(text, 'info');
            } else if (dungeonJumpState === 'requested' && text.startsWith('副本跳层：准备跳转')) {
                updateDungeonStatus(text + ' 未收到结果时可点停止。', 'info');
            }
        };
