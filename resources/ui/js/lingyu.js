        // 灵玉列表更新功能
        window.currentLingyuData = { items: [] };
        window.selectedLingyuIndices = new Set();

        window.updateLingyuUI = function(jsonStr) {
            let data;
            try {
                data = typeof jsonStr === 'string' ? JSON.parse(jsonStr) : jsonStr;
            } catch (error) {
                console.warn('灵玉列表解析失败', error);
                return;
            }
            if (!data || !Array.isArray(data.items)) return;
            const currentIndices = new Set();
            for (const item of data.items) {
                if (!item || !Number.isSafeInteger(item.symmIndex) || item.symmIndex < 0 ||
                    !Array.isArray(item.nativeList) || item.nativeList.some(attr => !attr ||
                        typeof attr.nativeName !== 'string' || !Number.isFinite(attr.nativeValue)) ||
                    currentIndices.has(String(item.symmIndex))) return;
                currentIndices.add(String(item.symmIndex));
            }
            window.currentLingyuData = data;
            for (const index of window.selectedLingyuIndices) {
                if (!currentIndices.has(index)) window.selectedLingyuIndices.delete(index);
            }
            window.renderLingyuList(data.items);
            window.updateSelectedLingyuDisplay();
        };

        window.renderLingyuList = function(items) {
            const listContainer = document.getElementById('lingyu-list');
            const countElement = document.getElementById('lingyu-count');

            if (!listContainer) return;

            listContainer.innerHTML = '';
            if (!items || items.length === 0) {
                listContainer.innerHTML = '<div style="text-align: center; padding: 20px; color: var(--color-text-tertiary); font-size: 10.5px;">暂无灵玉数据</div>';
                if (countElement) countElement.textContent = '0 个灵玉';
                return;
            }

            if (countElement) countElement.textContent = items.length + ' 个灵玉';

            items.forEach(item => {
                const isSelected = window.selectedLingyuIndices.has(String(item.symmIndex));
                const row = document.createElement('div');
                row.style.display = 'grid';
                row.style.gridTemplateColumns = '55px 40px 65px 1fr';
                row.style.padding = '3px 6px';
                row.style.borderBottom = '1px solid var(--color-border)';
                row.style.alignItems = 'center';
                row.style.minHeight = '24px';
                row.style.transition = 'background-color 0.1s linear';
                row.style.cursor = 'pointer';
                row.style.backgroundColor = isSelected ? 'var(--color-background-secondary)' : 'transparent';

                row.onclick = () => window.selectLingyu(item);
                row.onmouseover = () => {
                    if (!window.selectedLingyuIndices.has(String(item.symmIndex))) {
                        row.style.backgroundColor = 'var(--color-background-hover)';
                    }
                };
                row.onmouseout = () => {
                    if (!window.selectedLingyuIndices.has(String(item.symmIndex))) {
                        row.style.backgroundColor = 'transparent';
                    } else {
                        row.style.backgroundColor = 'var(--color-background-secondary)';
                    }
                };

                const petName = item.petName || '无';
                const petColor = item.petName ? 'var(--color-primary)' : 'var(--color-text-tertiary)';
                const symmName = item.symmName || '未知';

                let attrHtml = '';
                if (item.nativeList && item.nativeList.length > 0) {
                    item.nativeList.forEach(attr => {
                        attrHtml += `<span style="display: inline-block; background: #e8f5e8; color: #2e7d32; padding: 1px 3px; border-radius: 2px; margin-right: 2px; font-weight: 500; font-size: 9.5px;">${escapeHtml(attr.nativeName)}:${attr.nativeValue}</span>`;
                    });
                } else {
                    attrHtml = '<span style="color: var(--color-text-tertiary); font-size: 10.5px;">无</span>';
                }

                row.innerHTML = `
                    <div style="text-align: center; color: var(--color-text-primary); white-space: nowrap; overflow: hidden; text-overflow: ellipsis; font-size: 10.5px;">${escapeHtml(symmName)}</div>
                    <div style="text-align: center; color: var(--color-text-secondary); font-size: 10.5px;">${item.symmIndex}</div>
                    <div style="text-align: center; color: ${petColor}; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; font-size: 10.5px;">${escapeHtml(petName)}</div>
                    <div style="display: flex; flex-wrap: wrap; gap: 2px; font-size: 9.5px;">${attrHtml}</div>
                `;

                listContainer.appendChild(row);
            });
        };

        window.selectLingyu = function(item) {
            const index = String(item.symmIndex);
            const current = window.currentLingyuData.items.find(entry => entry.symmIndex === item.symmIndex);
            if (!current) return;
            const wasSelected = window.selectedLingyuIndices.has(index);
            window.selectedLingyuIndices.clear();
            if (!wasSelected) {
                window.selectedLingyuIndices.add(index);
                window.addToDecomposeQueueFromSelection(current);
            }
            window.renderLingyuList(window.currentLingyuData.items);
            window.updateSelectedLingyuDisplay();
        };

        // 从选择直接添加到分解队列的函数
        window.addToDecomposeQueueFromSelection = function(item) {
            const indexStr = String(item.symmIndex);

            // 检查是否已存在于分解队列中
            const exists = (pendingDecomposeIndices && pendingDecomposeIndices.has(indexStr)) ||
                window.decomposeQueue.some(q => q.index === indexStr);
            if (!exists) {
                window.decomposeQueue.push({
                    index: indexStr,
                    name: item.symmName || '未知',
                    level: item.symmLevel || 'N',
                    attrs: item.nativeList ? item.nativeList.map(attr => `${attr.nativeName}:${attr.nativeValue}`).join(',') : ''
                });

                // 重新渲染分解队列
                window.renderDecomposeQueue();
            }
        };

        window.updateSelectedLingyuDisplay = function() {
            const infoDiv = document.getElementById('selected-lingyu-info');
            if (!infoDiv) return;

            if (window.selectedLingyuIndices.size === 0) {
                infoDiv.innerHTML = '请从左侧列表选择灵玉';
                return;
            }

            let html = `<div style="font-weight: 600; color: var(--color-primary); margin-bottom: 4px; border-bottom: 1px solid var(--color-border); padding-bottom: 2px;">已选择 (${window.selectedLingyuIndices.size})</div>`;

            // 找到对应的灵玉对象并显示
            const selectedItems = (window.currentLingyuData.items || []).filter(item =>
                window.selectedLingyuIndices.has(String(item.symmIndex))
            );

            selectedItems.forEach(item => {
                let attrs = item.nativeList.map(a => `${a.nativeName}:${a.nativeValue}`).join(',');
                html += `
                    <div style="margin-bottom: 4px; padding: 2px; border-radius: 2px; background: rgba(0,0,0,0.02); border: 1px solid rgba(0,0,0,0.05);">
                        <div style="display: flex; justify-content: space-between;">
                            <span style="font-weight: 500;">${item.symmName}</span>
                            <span style="color: var(--color-text-tertiary);">#${item.symmIndex}</span>
                        </div>
                        <div style="font-size: 8.5px; color: var(--color-text-secondary);">${attrs || '无属性'}</div>
                    </div>
                `;
            });

            infoDiv.innerHTML = html;
        };

        window.queryLingyu = function() {
            // 调用C++端的灵玉查询函数
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({
                    type: 'query_lingyu'
                });
            }
        };

        // 分解队列功能
        window.decomposeQueue = []; // 存储要分解的灵玉对象 {index, name}
        let pendingDecomposeIndices = null;



        window.clearDecomposeQueue = function() {
            if (!window.decomposeQueue || window.decomposeQueue.length === 0) {
                return;
            }

            // 不使用confirm，直接清空队列
            window.decomposeQueue = [];
            window.renderDecomposeQueue();
        };

        // 从分解队列中移除单个项目
        window.removeItemFromDecomposeQueue = function(index) {
            // 从队列中移除指定索引的项目
            window.decomposeQueue = window.decomposeQueue.filter(q => q.index !== index);

            // 重新渲染队列
            window.renderDecomposeQueue();
        };

        window.renderDecomposeQueue = function() {
            try {
                var listContainer = document.getElementById('decompose-list');
                var countElement = document.getElementById('decompose-queue-count');

                if (!listContainer) return;

                if (!window.decomposeQueue) {
                    window.decomposeQueue = [];
                }

                if (window.decomposeQueue.length === 0) {
                    listContainer.innerHTML = '<div style="text-align:center;padding:10px;color:var(--color-text-tertiary);font-size:10.5px;">未添加灵玉</div>';
                    if (countElement) countElement.textContent = '已添加: 0 个灵玉';
                    return;
                }

                if (countElement) countElement.textContent = '已添加: ' + window.decomposeQueue.length + ' 个灵玉';

                // 使用flexbox布局，一行显示两个项目
                var html = '<div style="display:flex;flex-wrap:wrap;gap:3px;">';
                for (var i = 0; i < window.decomposeQueue.length; i++) {
                    var item = window.decomposeQueue[i];
                    // 每个项目包含序号、名称、属性和删除按钮
                    html += '<div style="flex:1;min-width:130px;max-width:220px;display:flex;align-items:center;padding:3px 5px;border:1px solid var(--color-border);border-radius:3px;align-items:center;gap:4px;font-size:9.5px;">';
                    // 序号
                    html += '<span style="display:inline-block;background:var(--color-background-secondary);color:var(--color-text-primary);padding:1px 4px;border-radius:2px;font-size:9.5px;font-weight:500;white-space:nowrap;flex-shrink:0;">#' + item.index + '</span>';
                    // 名称
                    html += '<span style="color:var(--color-text-primary);font-size:10.5px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;flex:1;min-width:0;">' + escapeHtml(item.name || '未知') + '</span>';
                    // 属性（简约显示）
                    if (item.attrs && item.attrs.length > 0) {
                        html += '<span style="display:inline-block;background:#e8f5e8;color:#2e7d32;padding:1px 3px;border-radius:2px;font-weight:500;font-size:8.5px;flex-shrink:0;">' + escapeHtml(item.attrs) + '</span>';
                    }
                    // 美化的删除按钮
                    html += '<button onclick="window.removeItemFromDecomposeQueue(\'' + item.index + '\')" style="width:16px;height:16px;border:none;border-radius:50%;background:var(--color-text-tertiary);color:white;font-size:9.5px;cursor:pointer;display:flex;align-items:center;justify-content:center;font-weight:bold;">×</button>';
                    html += '</div>';
                }
                html += '</div>';
                listContainer.innerHTML = html;
            } catch (e) {
            }
        };

        window.decomposeAllInQueue = function() {
            if (pendingDecomposeIndices) {
                window.updateHelperText('正在分解中，请稍候…');
                return;
            }
            const indices = window.decomposeQueue.map(item => item.index);
            if (!indices.length) {
                window.updateHelperText('分解队列为空，请先添加灵玉');
                return;
            }
            if (!window.chrome || !window.chrome.webview || !window.chrome.webview.postMessage) {
                window.updateHelperText('当前环境无法提交分解请求');
                return;
            }
            pendingDecomposeIndices = new Set(indices);
            try {
                window.chrome.webview.postMessage({ type: 'decompose_lingyu_batch', indices });
            } catch (error) {
                pendingDecomposeIndices = null;
                window.updateHelperText('无法提交分解请求');
            }
        };

        window.onDecomposeComplete = function() {
            if (!pendingDecomposeIndices) return;
            const submitted = pendingDecomposeIndices;
            pendingDecomposeIndices = null;
            window.decomposeQueue = window.decomposeQueue.filter(item => !submitted.has(item.index));
            window.renderDecomposeQueue();
            window.queryLingyu();
        };
